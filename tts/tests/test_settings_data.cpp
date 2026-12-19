#include <string>

#include "Speech/SettingsData.hpp"
#include "rapidjson/document.h"
#include "test_harness.hpp"

using StandaloneStreamChat::Speech::readSettings;
using StandaloneStreamChat::Speech::Settings;
using StandaloneStreamChat::Speech::writeSettings;
namespace speech = StandaloneStreamChat::Speech;

namespace {

rapidjson::Document parsed(const char* json) {
  rapidjson::Document doc;
  doc.Parse(json);
  return doc;
}

}  // namespace

TEST(settings_empty_object_gets_every_default_written_into_it) {
  rapidjson::Document doc;
  doc.SetObject();
  Settings settings;
  CHECK(readSettings(doc, settings));

  CHECK(!doc["enabled"].GetBool());  // TTS stays off until it is switched on.
  CHECK(doc["showBar"].GetBool());   // Files from before this setting keep their bar.
  CHECK_EQ(doc["volume"].GetFloat(), 1.0f);
  CHECK(!doc["pauseWithGame"].GetBool());
  CHECK_EQ(doc["userCooldownSeconds"].GetInt(), 10);
  CHECK_EQ(doc["panelX"].GetFloat(), speech::PanelPose{}.x);

  // With nothing missing the second time, nothing was added.
  Settings again;
  CHECK(!readSettings(doc, again));
}

TEST(settings_saved_values_load_back_unchanged) {
  rapidjson::Document doc;
  doc.SetObject();
  Settings saved;
  saved.enabled = true;
  saved.showBar = false;
  saved.volume = 0.5f;
  saved.duckMusicPercent = 25;
  saved.voice = 2;
  saved.rate = 0.75f;
  saved.speakName = false;
  saved.speakPlatform = true;
  saved.prefixOnly = true;
  saved.userCooldownSeconds = 30;
  saved.maxChars = 80;
  saved.pauseWithGame = true;
  saved.betweenSongsOnly = true;
  saved.protectiveMode = false;
  saved.panelPose = {0.5f, 1.25f, -0.75f, 10.0f, -20.0f};
  writeSettings(doc, saved);

  Settings loaded;
  CHECK(!readSettings(doc, loaded));
  CHECK(loaded.enabled);
  CHECK(!loaded.showBar);
  CHECK_EQ(loaded.volume, 0.5f);
  CHECK_EQ(loaded.duckMusicPercent, 25);
  CHECK_EQ(loaded.voice, 2);
  CHECK_EQ(loaded.rate, 0.75f);
  CHECK(!loaded.speakName);
  CHECK(loaded.speakPlatform);
  CHECK(loaded.prefixOnly);
  CHECK_EQ(loaded.userCooldownSeconds, 30);
  CHECK_EQ(loaded.maxChars, 80);
  CHECK(loaded.pauseWithGame);
  CHECK(loaded.betweenSongsOnly);
  CHECK(!loaded.protectiveMode);
  CHECK_EQ(loaded.panelPose.x, 0.5f);
  CHECK_EQ(loaded.panelPose.y, 1.25f);
  CHECK_EQ(loaded.panelPose.z, -0.75f);
  CHECK_EQ(loaded.panelPose.pitch, 10.0f);
  CHECK_EQ(loaded.panelPose.yaw, -20.0f);
}

TEST(settings_writing_twice_updates_in_place) {
  rapidjson::Document doc;
  doc.SetObject();
  Settings settings;
  writeSettings(doc, settings);
  const unsigned members = doc.MemberCount();

  settings.volume = 0.5f;
  writeSettings(doc, settings);
  CHECK_EQ(doc.MemberCount(), members);
  CHECK_EQ(doc["volume"].GetFloat(), 0.5f);
}

TEST(settings_out_of_range_values_are_clamped) {
  rapidjson::Document doc = parsed(
      R"({"voice": 99, "volume": 50, "duckMusicPercent": 500, "rate": 0.001, "userCooldownSeconds": -5, "maxChars": 100000, "panelX": 9999})");
  Settings settings;
  readSettings(doc, settings);
  CHECK_EQ(settings.volume, speech::kVolumeMax);
  CHECK_EQ(settings.duckMusicPercent, 100);
  CHECK_EQ(settings.voice, static_cast<int>(speech::kVoices.size()) - 1);
  CHECK_EQ(settings.rate, speech::kRateMin);
  CHECK_EQ(settings.userCooldownSeconds, 0);
  CHECK_EQ(settings.maxChars, speech::kMaxCharsMax);
  CHECK_EQ(settings.panelPose.x, 20.0f);
}

TEST(settings_wrong_types_fall_back_to_defaults) {
  rapidjson::Document doc = parsed(R"({"volume": "loud", "enabled": 7, "maxChars": 12.5, "speakName": null})");
  Settings settings;
  readSettings(doc, settings);
  const Settings defaults;
  CHECK_EQ(settings.volume, defaults.volume);
  CHECK_EQ(settings.enabled, defaults.enabled);
  CHECK_EQ(settings.maxChars, defaults.maxChars);
  CHECK_EQ(settings.speakName, defaults.speakName);

  // Saving then repairs the object, replacing each wrong type with a good value.
  writeSettings(doc, settings);
  CHECK(doc["volume"].IsNumber());
  CHECK(doc["enabled"].IsBool());
}

TEST(settings_saving_keeps_keys_it_does_not_know) {
  rapidjson::Document doc = parsed(R"({"fromANewerVersion": "keep me"})");
  Settings settings;
  readSettings(doc, settings);
  writeSettings(doc, settings);
  CHECK_EQ(std::string(doc["fromANewerVersion"].GetString()), "keep me");
}
