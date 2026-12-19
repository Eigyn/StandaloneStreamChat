#pragma once

#include <algorithm>

#include "Speech/Voices.hpp"

// The text-to-speech settings and how they map to the "Speech" object in the config file.
// Independent of the game, so the tests can run it. There is one list of settings, in
// visitSettings(), which both loading and saving go through, so that a key cannot be read
// under one name and written under another.

namespace StandaloneStreamChat::Speech {

// Where the control bar sits in the play area. The default is the lower left of the
// normal forward view, clear of the note path, roughly 1.2 m from the player and angled
// toward them. There is no roll: the bar always stays upright.
struct PanelPose {
    float x = -0.78f;
    float y = 0.45f;
    float z = 0.88f;
    float pitch = 25.0f;
    float yaw = -41.0f;
};

// Limits for the settings on the TTS tab.
inline constexpr float kVolumeMin = 0.0f;
inline constexpr float kVolumeMax = 1.0f;  // The output is already at full scale here.
inline constexpr float kRateMin = 0.5f;
inline constexpr float kRateMax = 2.0f;
inline constexpr int kCooldownSecondsMax = 60;
inline constexpr int kMaxCharsMin = 40;
inline constexpr int kMaxCharsMax = 200;

struct Settings {
    // "Enable TTS". Off by default, so an update never starts talking without being asked to.
    bool enabled = false;
    bool showBar = true;  // "Enable Transport Control Bar": shown while TTS is on.

    int voice = 0;  // index into kVoices
    float volume = 1.0f;  // Multiplied by the bundled voice's make-up gain.
    // How much quieter the game's music and note sounds get while speech plays: 0 = not at
    // all, 100 = silent. ("Music" in the name predates the note sounds.)
    int duckMusicPercent = 60;
    float rate = 1.0f;
    bool speakName = true;
    bool speakPlatform = false;

    bool prefixOnly = false;  // Only read messages that start with !tts.
    int userCooldownSeconds = 10;
    int maxChars = 160;

    bool pauseWithGame = false;  // Off means speech carries on through the game's pause menu.
    bool betweenSongsOnly = false;
    bool protectiveMode = true;

    PanelPose panelPose;
};

template <typename Visitor>
void visitSettings(Settings& s, Visitor& v) {
    v.boolean("enabled", s.enabled);
    v.boolean("showBar", s.showBar);

    v.integer("voice", s.voice, 0, static_cast<int>(kVoices.size()) - 1);
    v.number("volume", s.volume, kVolumeMin, kVolumeMax);
    v.integer("duckMusicPercent", s.duckMusicPercent, 0, 100);
    v.number("rate", s.rate, kRateMin, kRateMax);
    v.boolean("speakName", s.speakName);
    v.boolean("speakPlatform", s.speakPlatform);

    v.boolean("prefixOnly", s.prefixOnly);
    v.integer("userCooldownSeconds", s.userCooldownSeconds, 0, kCooldownSecondsMax);
    v.integer("maxChars", s.maxChars, kMaxCharsMin, kMaxCharsMax);

    v.boolean("pauseWithGame", s.pauseWithGame);
    v.boolean("betweenSongsOnly", s.betweenSongsOnly);
    v.boolean("protectiveMode", s.protectiveMode);

    // A saved position outside this range is treated as damaged: the bar would be out of reach.
    constexpr float kMaxPanelDistance = 20.0f;
    v.number("panelX", s.panelPose.x, -kMaxPanelDistance, kMaxPanelDistance);
    v.number("panelY", s.panelPose.y, -kMaxPanelDistance, kMaxPanelDistance);
    v.number("panelZ", s.panelPose.z, -kMaxPanelDistance, kMaxPanelDistance);
    v.number("panelPitch", s.panelPose.pitch, -360.0f, 360.0f);
    v.number("panelYaw", s.panelPose.yaw, -360.0f, 360.0f);
}

namespace detail {

    // Fills settings from a document. A key that is missing is added with its default, so that
    // the file lists every option. A value of the wrong type falls back to the default.
    template <typename Document>
    class SettingsReader {
       public:
        explicit SettingsReader(Document& doc) : doc_(doc) {}
        bool changed = false;

        void boolean(const char* key, bool& field) {
            const auto it = doc_.FindMember(key);
            if (it == doc_.MemberEnd()) {
                add(key, field);
            } else if (it->value.IsBool()) {
                field = it->value.GetBool();
            }
        }

        void number(const char* key, float& field, float low, float high) {
            const auto it = doc_.FindMember(key);
            if (it == doc_.MemberEnd()) {
                add(key, field);
            } else if (it->value.IsNumber()) {
                field = std::clamp(it->value.GetFloat(), low, high);
            }
        }

        void integer(const char* key, int& field, int low, int high) {
            const auto it = doc_.FindMember(key);
            if (it == doc_.MemberEnd()) {
                add(key, field);
            } else if (it->value.IsInt()) {
                field = std::clamp(it->value.GetInt(), low, high);
            }
        }

       private:
        template <typename T>
        void add(const char* key, T value) {
            typename Document::ValueType name(key, doc_.GetAllocator());
            doc_.AddMember(name, value, doc_.GetAllocator());
            changed = true;
        }

        Document& doc_;
    };

    // Writes settings into a document. Keys it does not know about are left in place.
    template <typename Document>
    class SettingsWriter {
       public:
        explicit SettingsWriter(Document& doc) : doc_(doc) {}

        void boolean(const char* key, bool& field) {
            typename Document::ValueType value(field);
            set(key, value);
        }

        void number(const char* key, float& field, float, float) {
            typename Document::ValueType value(field);
            set(key, value);
        }

        void integer(const char* key, int& field, int, int) {
            typename Document::ValueType value(field);
            set(key, value);
        }

       private:
        void set(const char* key, typename Document::ValueType& value) {
            const auto it = doc_.FindMember(key);
            if (it != doc_.MemberEnd()) {
                it->value = value;
            } else {
                typename Document::ValueType name(key, doc_.GetAllocator());
                doc_.AddMember(name, value, doc_.GetAllocator());
            }
        }

        Document& doc_;
    };

}  // namespace detail

// Returns true if the document gained keys.
template <typename Document>
bool readSettings(Document& doc, Settings& settings) {
    detail::SettingsReader<Document> reader(doc);
    visitSettings(settings, reader);
    return reader.changed;
}

template <typename Document>
void writeSettings(Document& doc, Settings& settings) {
    detail::SettingsWriter<Document> writer(doc);
    visitSettings(settings, writer);
}

}  // namespace StandaloneStreamChat::Speech
