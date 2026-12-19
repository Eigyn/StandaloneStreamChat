#include "Compat.hpp"

#include "Config.hpp"
#include "StoredFile.hpp"
#include "Chat/ChatFilter.hpp"
#include "Requests/RequestPermission.hpp"
#include "logging.hpp"

#include "scotland2/shared/modloader.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <fstream>
#include <iterator>

namespace StandaloneStreamChat {
    namespace {
        Config config;
        // Set during startup, before the queue saver runs. A full disk must leave a copy
        // eligible for retry even if settings or requests change during this run.
        bool canSaveConfig = true;
        bool canSaveQueue = true;

        std::filesystem::path ConfigPath() { return ConfigDirectory() / (MOD_ID ".json"); }

        void Read(rapidjson::Value const& obj, char const* key, std::string& out) {
            auto it = obj.FindMember(key);
            if (it != obj.MemberEnd() && it->value.IsString())
                out = it->value.GetString();
        }

        void Read(rapidjson::Value const& obj, char const* key, bool& out) {
            auto it = obj.FindMember(key);
            if (it != obj.MemberEnd() && it->value.IsBool())
                out = it->value.GetBool();
        }

        void Read(rapidjson::Value const& obj, char const* key, float& out) {
            auto it = obj.FindMember(key);
            if (it != obj.MemberEnd() && it->value.IsNumber()) {
                double value = it->value.GetDouble();
                if (std::isfinite(value) && std::abs(value) <= std::numeric_limits<float>::max())
                    out = static_cast<float>(value);
            }
        }

        void Read(rapidjson::Value const& obj, char const* key, int& out) {
            auto it = obj.FindMember(key);
            if (it != obj.MemberEnd() && it->value.IsInt())
                out = it->value.GetInt();
        }

        // A missing key is an older config. A present but unreadable key must
        // not enable requests or reverse which viewers/messages are allowed.
        bool ReadFilterMode(rapidjson::Value const& obj, char const* key, bool& allow) {
            auto it = obj.FindMember(key);
            if (it == obj.MemberEnd())
                return true;
            auto const& value = it->value;
            if (value.IsBool())
                allow = value.GetBool();
            else if (value.IsUint() && value.GetUint() <= 1)
                allow = value.GetUint() == 1;
            else if (value == "true" || value == "1")
                allow = true;
            else if (value == "false" || value == "0")
                allow = false;
            else
                return false;
            return true;
        }

        // Lowercase and trimmed, as the Filters tab adds them; anything else in the file is fixed up.
        bool ReadFilterList(rapidjson::Value const& obj, char const* key, std::vector<std::string>& out, bool words) {
            auto it = obj.FindMember(key);
            if (it == obj.MemberEnd())
                return true;
            if (!it->value.IsArray())
                return false;
            out.clear();
            bool valid = true;
            for (auto const& item : it->value.GetArray()) {
                if (!item.IsString()) {
                    valid = false;
                    continue;
                }
                auto entry = Chat::NormalizeFilterEntry({item.GetString(), item.GetStringLength()}, words);
                if (!entry.empty() && std::find(out.begin(), out.end(), entry) == out.end())
                    out.push_back(std::move(entry));
            }
            return valid;
        }

        template <typename T>
        void Read(rapidjson::Value const& obj, char const* key, Shared<T>& out) {
            T value = out;
            Read(obj, key, value);
            out = value;
        }

        // Before 0.10.0 the mod's ID was SimpleBSStreamChat, and its saved
        // files carried that name. They're copied once, so settings and the
        // queue carry over; the originals stay for anyone going back.
        constexpr std::string_view LegacyId = "SimpleBSStreamChat";

        bool CopyLegacyFile(std::string_view suffix) {
            auto directory = ConfigDirectory();
            auto from = directory / (std::string(LegacyId) + std::string(suffix));
            auto to = directory / (std::string(MOD_ID) + std::string(suffix));
            std::error_code ec;
            // Only a full disk should block future saves for a migration retry.
            // A legacy directory or inaccessible file must not disable saving forever.
            auto failed = [&](std::error_code error) {
                WARNING("Could not copy {} to {}: {}", from.string(), to.string(), error.message());
                return error != std::errc::no_space_on_device;
            };
            if (std::filesystem::exists(to, ec))
                return true;
            if (ec)
                return failed(ec);
            if (!std::filesystem::exists(from, ec))
                return ec ? failed(ec) : true;
            auto temp = to;
            temp += ".migrating";
            std::filesystem::copy_file(from, temp, std::filesystem::copy_options::overwrite_existing, ec);
            if (!ec)
                std::filesystem::rename(temp, to, ec);
            if (ec) {
                std::error_code ignored;
                std::filesystem::remove(temp, ignored);
                return failed(ec);
            }
            INFO("Copied {} from {}", to.filename().string(), from.filename().string());
            return true;
        }
    }

    Config& GetConfig() { return config; }

    void ApplyFilterConfig() {
        Chat::SetFilters({config.filterUsers, config.filterUsersAllow}, {config.filterWords, config.filterWordsAllow}, config.hideCommands);
    }

    std::filesystem::path ConfigDirectory() { return modloader::get_external_dir() / "Configs"; }

    bool WriteFileReplacing(std::filesystem::path const& path, std::string_view contents) {
        std::error_code ec;
        if (!canSaveQueue && path == ConfigDirectory() / (MOD_ID ".Requests.json"))
            return false;
        std::filesystem::create_directories(path.parent_path(), ec);
        auto temp = path;
        temp += ".tmp";
        {
            std::ofstream file(temp, std::ios::binary | std::ios::trunc);
            file.write(contents.data(), static_cast<std::streamsize>(contents.size()));
            file.close();
            if (!file) {
                std::filesystem::remove(temp, ec);
                return false;
            }
        }
        std::filesystem::rename(temp, path, ec);
        if (ec) {
            std::error_code ignored;
            std::filesystem::remove(temp, ignored);
            return false;
        }
        return true;
    }

    void LoadConfig() {
        auto migration = ConfigDirectory() / (MOD_ID ".LegacyMigrated");
        std::error_code migrationError;
        bool migrated = std::filesystem::exists(migration, migrationError);
        canSaveConfig = canSaveQueue = migrationError != std::errc::no_space_on_device;
        if (!migrated && !migrationError) {
            canSaveConfig = CopyLegacyFile(".json");
            canSaveQueue = CopyLegacyFile(".Requests.json");
            if (canSaveConfig && canSaveQueue && !WriteFileReplacing(migration, "1\n"))
                WARNING("Could not record completed config migration");
        }

        auto path = ConfigPath();
        std::string json;
        auto result = Storage::Read(path, json);
        if (result == Storage::ReadResult::Error) {
            canSaveConfig = false;
            ERROR("Cannot read config {}, leaving it untouched", path.string());
            return;
        }
        if (result == Storage::ReadResult::Missing) {
            if (canSaveConfig) {
                INFO("No config at {}, writing defaults", path.string());
                SaveConfig();
            }
            return;
        }

        rapidjson::Document doc;
        doc.Parse(json.c_str(), json.size());
        if (doc.HasParseError() || !doc.IsObject()) {
            if (!Storage::MoveAside(path)) {
                canSaveConfig = false;
                ERROR("Could not move invalid config {} aside, disabling saves", path.string());
            } else {
                ERROR("Moved invalid config {} aside, using defaults", path.string());
            }
            return;
        }

        Read(doc, "TwitchChannel", config.twitchChannel);
        Read(doc, "EnableTwitch", config.enableTwitch);
        Read(doc, "YouTubeChannel", config.youTubeChannel);
        Read(doc, "EnableYouTube", config.enableYouTube);
        Read(doc, "KickChannel", config.kickChannel);
        Read(doc, "EnableKick", config.enableKick);
        Read(doc, "ShowPanel", config.showPanel);
        Read(doc, "ShowSystemMessages", config.showSystemMessages);
        Read(doc, "ShowPlatformIcons", config.showPlatformIcons);
        Read(doc, "EmojiImages", config.emojiImages);
        Read(doc, "AnimatedEmotes", config.animatedEmotes);
        Read(doc, "HighlightMessages", config.highlightMessages);
        Read(doc, "HighlightOpacity", config.highlightOpacity);
        Read(doc, "ShowViewerCounts", config.showViewerCounts);
        Read(doc, "FontSize", config.fontSize);
        Read(doc, "ViewerCountSize", config.viewerCountSize);
        Read(doc, "PanelWidth", config.panelWidth);
        Read(doc, "PanelHeight", config.panelHeight);
        Read(doc, "CurveAmount", config.curveAmount);
        Read(doc, "CornerRadius", config.cornerRadius);
        Read(doc, "BackgroundColor", config.backgroundColor);
        Read(doc, "BackgroundOpacity", config.backgroundOpacity);
        Read(doc, "PanelTexture", config.panelTexture);
        Read(doc, "PanelTextureFit", config.panelTextureFit);
        Read(doc, "PanelTextureSize", config.panelTextureSize);
        Read(doc, "PanelTextureOpacity", config.panelTextureOpacity);
        if (config.panelTextureFit < 0 || config.panelTextureFit > 2)
            config.panelTextureFit = 1;
        config.panelTextureSize = std::clamp(config.panelTextureSize, 10.0f, 200.0f);
        config.panelTextureOpacity = std::clamp(config.panelTextureOpacity, 0.0f, 3.0f);
        // Keep file overrides within the appearance sliders' ranges before allocating UI.
        config.fontSize = std::clamp(config.fontSize, 2.0f, 6.0f);
        config.viewerCountSize = std::clamp(config.viewerCountSize, 1.5f, 6.0f);
        config.panelWidth = std::clamp(config.panelWidth, 70.0f, 300.0f);
        config.panelHeight = std::clamp(config.panelHeight, 30.0f, 200.0f);
        config.curveAmount = std::clamp(config.curveAmount, 0.0f, 10.0f);
        config.cornerRadius = std::min(config.cornerRadius, 10.0f);  // negative selects the default
        config.highlightOpacity = std::clamp(config.highlightOpacity, 0.1f, 1.0f);
        config.backgroundOpacity = std::clamp(config.backgroundOpacity, 0.0f, 1.0f);
        Read(doc, "PanelUnlocked", config.panelUnlocked);
        Read(doc, "PanelMoveMode", config.panelMoveMode);
        if (config.panelMoveMode < 0 || config.panelMoveMode > 3)
            config.panelMoveMode = 0;
        Read(doc, "PositionX", config.positionX);
        Read(doc, "PositionY", config.positionY);
        Read(doc, "PositionZ", config.positionZ);
        Read(doc, "RotationX", config.rotationX);
        Read(doc, "RotationY", config.rotationY);
        Read(doc, "SeparatePlayingPosition", config.separatePlayingPosition);
        Read(doc, "PlayingPositionX", config.playingPositionX);
        Read(doc, "PlayingPositionY", config.playingPositionY);
        Read(doc, "PlayingPositionZ", config.playingPositionZ);
        Read(doc, "PlayingRotationX", config.playingRotationX);
        Read(doc, "PlayingRotationY", config.playingRotationY);
        if (auto it = doc.FindMember("EnableSongRequests"); it != doc.MemberEnd())
            config.enableSongRequests = it->value.IsTrue();
        if (auto it = doc.FindMember("WhoCanRequest"); it != doc.MemberEnd())
            config.whoCanRequest = it->value.IsInt() ? it->value.GetInt() : Requests::BroadcasterOnly;
        if (!Requests::IsWhoCanRequest(config.whoCanRequest)) {
            WARNING("WhoCanRequest {} is not 0, 1 or 2; only the broadcaster can request", config.whoCanRequest.Get());
            config.whoCanRequest = Requests::BroadcasterOnly;
        }
        Read(doc, "PerUserCooldownSeconds", config.perUserCooldownSeconds);
        Read(doc, "AllowDuplicates", config.allowDuplicates);
        Read(doc, "MaxRequestsPerUser", config.maxRequestsPerUser);
        Read(doc, "MaxQueueSize", config.maxQueueSize);
        Read(doc, "MinRatingPercent", config.minRatingPercent);
        Read(doc, "MaxLengthMinutes", config.maxLengthMinutes);
        Read(doc, "MaxNps", config.maxNps);
        Read(doc, "PersistRequestQueue", config.persistRequestQueue);
        bool userList = ReadFilterList(doc, "FilterUsers", config.filterUsers, false);
        bool wordList = ReadFilterList(doc, "FilterWords", config.filterWords, true);
        bool userMode = ReadFilterMode(doc, "FilterUsersAllow", config.filterUsersAllow);
        bool wordMode = ReadFilterMode(doc, "FilterWordsAllow", config.filterWordsAllow);
        config.filterSettingsInvalid = !userList || !wordList || !userMode || !wordMode;
        if (config.filterSettingsInvalid) {
            WARNING("{}", FilterSettingsWarning);
            config.enableTwitch = config.enableYouTube = config.enableKick = false;
        }
        if (auto it = doc.FindMember("HideCommands"); it != doc.MemberEnd())
            config.hideCommands = !it->value.IsFalse();
        if (auto it = doc.FindMember("HideFilteredWords"); it != doc.MemberEnd())
            config.hideFilteredWords = !it->value.IsFalse();
        if (auto it = doc.FindMember("Speech"); it != doc.MemberEnd() && it->value.IsObject()) {
            rapidjson::Document speech;
            speech.CopyFrom(it->value, speech.GetAllocator());
            Speech::readSettings(speech, config.speech);
        }
        ApplyFilterConfig();
    }

    void SaveConfig() {
        if (!canSaveConfig)
            return;
        rapidjson::StringBuffer buffer;
        rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
        writer.StartObject();
        writer.Key("TwitchChannel"); writer.String(config.twitchChannel.c_str(), config.twitchChannel.size());
        writer.Key("EnableTwitch"); writer.Bool(config.enableTwitch);
        writer.Key("YouTubeChannel"); writer.String(config.youTubeChannel.c_str(), config.youTubeChannel.size());
        writer.Key("EnableYouTube"); writer.Bool(config.enableYouTube);
        writer.Key("KickChannel"); writer.String(config.kickChannel.c_str(), config.kickChannel.size());
        writer.Key("EnableKick"); writer.Bool(config.enableKick);
        writer.Key("ShowPanel"); writer.Bool(config.showPanel);
        writer.Key("ShowSystemMessages"); writer.Bool(config.showSystemMessages);
        writer.Key("ShowPlatformIcons"); writer.Bool(config.showPlatformIcons);
        writer.Key("EmojiImages"); writer.Bool(config.emojiImages);
        writer.Key("AnimatedEmotes"); writer.Bool(config.animatedEmotes);
        writer.Key("HighlightMessages"); writer.Bool(config.highlightMessages);
        writer.Key("HighlightOpacity"); writer.Double(config.highlightOpacity);
        writer.Key("ShowViewerCounts"); writer.Bool(config.showViewerCounts);
        writer.Key("FontSize"); writer.Double(config.fontSize);
        writer.Key("ViewerCountSize"); writer.Double(config.viewerCountSize);
        writer.Key("PanelWidth"); writer.Double(config.panelWidth);
        writer.Key("PanelHeight"); writer.Double(config.panelHeight);
        writer.Key("CurveAmount"); writer.Double(config.curveAmount);
        writer.Key("CornerRadius"); writer.Double(config.cornerRadius);
        writer.Key("BackgroundColor"); writer.String(config.backgroundColor.c_str(), config.backgroundColor.size());
        writer.Key("BackgroundOpacity"); writer.Double(config.backgroundOpacity);
        writer.Key("PanelTexture"); writer.String(config.panelTexture.c_str(), config.panelTexture.size());
        writer.Key("PanelTextureFit"); writer.Int(config.panelTextureFit);
        writer.Key("PanelTextureSize"); writer.Double(config.panelTextureSize);
        writer.Key("PanelTextureOpacity"); writer.Double(config.panelTextureOpacity);
        writer.Key("PanelUnlocked"); writer.Bool(config.panelUnlocked);
        writer.Key("PanelMoveMode"); writer.Int(config.panelMoveMode);
        writer.Key("PositionX"); writer.Double(config.positionX);
        writer.Key("PositionY"); writer.Double(config.positionY);
        writer.Key("PositionZ"); writer.Double(config.positionZ);
        writer.Key("RotationX"); writer.Double(config.rotationX);
        writer.Key("RotationY"); writer.Double(config.rotationY);
        writer.Key("SeparatePlayingPosition"); writer.Bool(config.separatePlayingPosition);
        writer.Key("PlayingPositionX"); writer.Double(config.playingPositionX);
        writer.Key("PlayingPositionY"); writer.Double(config.playingPositionY);
        writer.Key("PlayingPositionZ"); writer.Double(config.playingPositionZ);
        writer.Key("PlayingRotationX"); writer.Double(config.playingRotationX);
        writer.Key("PlayingRotationY"); writer.Double(config.playingRotationY);
        writer.Key("EnableSongRequests"); writer.Bool(config.enableSongRequests);
        writer.Key("WhoCanRequest"); writer.Int(config.whoCanRequest);
        writer.Key("PerUserCooldownSeconds"); writer.Int(config.perUserCooldownSeconds);
        writer.Key("AllowDuplicates"); writer.Bool(config.allowDuplicates);
        writer.Key("MaxRequestsPerUser"); writer.Int(config.maxRequestsPerUser);
        writer.Key("MaxQueueSize"); writer.Int(config.maxQueueSize);
        writer.Key("MinRatingPercent"); writer.Int(config.minRatingPercent);
        writer.Key("MaxLengthMinutes"); writer.Int(config.maxLengthMinutes);
        writer.Key("MaxNps"); writer.Double(config.maxNps);
        writer.Key("PersistRequestQueue"); writer.Bool(config.persistRequestQueue);
        auto writeList = [&writer](std::vector<std::string> const& list) {
            writer.StartArray();
            for (auto const& item : list)
                writer.String(item.c_str(), item.size());
            writer.EndArray();
        };
        writer.Key("FilterUsers"); writeList(config.filterUsers);
        writer.Key("FilterUsersAllow"); writer.Bool(config.filterUsersAllow);
        writer.Key("FilterWords"); writeList(config.filterWords);
        writer.Key("FilterWordsAllow"); writer.Bool(config.filterWordsAllow);
        writer.Key("HideCommands"); writer.Bool(config.hideCommands);
        writer.Key("HideFilteredWords"); writer.Bool(config.hideFilteredWords);
        rapidjson::Document speech;
        speech.SetObject();
        Speech::writeSettings(speech, config.speech);
        writer.Key("Speech"); speech.Accept(writer);
        writer.EndObject();

        auto path = ConfigPath();
        if (!WriteFileReplacing(path, {buffer.GetString(), buffer.GetSize()}))
            ERROR("Could not write config {}", path.string());
    }
}
