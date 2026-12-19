#include <string>

#include "bstts/message_policy.hpp"
#include "test_harness.hpp"

using namespace bstts;

namespace {

constexpr TimeMs kNow = 100'000;

ChatMessage make(std::string id, std::string author, std::string text, TimeMs at = kNow) {
  ChatMessage m;
  m.platform = Platform::Twitch;
  m.channelId = "chan";
  m.messageId = std::move(id);
  m.authorId = std::move(author);
  m.displayName = "Sam";
  m.rawText = std::move(text);
  m.providerTimeMs = at;
  m.receiptTimeMs = at;
  return m;
}

Verdict verdictOf(MessagePolicy& policy, const ChatMessage& message, TimeMs now = kNow) {
  Verdict verdict = Verdict::Accepted;
  policy.evaluate(message, now, verdict);
  return verdict;
}

}  // namespace

TEST(policy_accepts_and_builds_spoken_line) {
  MessagePolicy policy{PolicyConfig{}};
  Verdict verdict = Verdict::Duplicate;
  const auto item = policy.evaluate(make("1", "a", "hello there"), kNow, verdict);
  CHECK(verdict == Verdict::Accepted);
  CHECK(item.has_value());
  CHECK_EQ(item->text, "Sam says hello there");
  CHECK(item->estimatedMs > 0);
  CHECK_EQ(policy.counts()[static_cast<std::size_t>(Verdict::Accepted)], std::uint64_t{1});
}

TEST(policy_name_and_platform_prefix_options) {
  PolicyConfig withPlatform;
  withPlatform.speakPlatform = true;
  MessagePolicy a{withPlatform};
  Verdict v = Verdict::Accepted;
  CHECK_EQ(a.evaluate(make("1", "a", "hi"), kNow, v)->text, "Sam on Twitch says hi");

  PolicyConfig noName;
  noName.speakName = false;
  MessagePolicy b{noName};
  CHECK_EQ(b.evaluate(make("1", "a", "hi"), kNow, v)->text, "hi");

  // An unpronounceable name is left out rather than spoken as nothing.
  MessagePolicy c{PolicyConfig{}};
  ChatMessage message = make("1", "a", "hi");
  message.displayName = "\xE4\xBD\xA0\xE5\xA5\xBD";
  CHECK_EQ(c.evaluate(message, kNow, v)->text, "hi");
}

TEST(policy_deduplicates_by_platform_channel_and_id_only) {
  MessagePolicy policy{PolicyConfig{}};
  CHECK(verdictOf(policy, make("1", "a", "hi")) == Verdict::Accepted);
  CHECK(verdictOf(policy, make("1", "a", "hi")) == Verdict::Duplicate);

  // Different people saying the same thing is not a duplicate.
  CHECK(verdictOf(policy, make("2", "b", "hi")) == Verdict::Accepted);

  // The same message ID elsewhere is a different message.
  ChatMessage otherChannel = make("1", "c", "hi");
  otherChannel.channelId = "elsewhere";
  CHECK(verdictOf(policy, otherChannel) == Verdict::Accepted);
  ChatMessage otherPlatform = make("1", "d", "hi");
  otherPlatform.platform = Platform::YouTube;
  CHECK(verdictOf(policy, otherPlatform) == Verdict::Accepted);
}

TEST(policy_prefix_mode) {
  PolicyConfig config;
  config.mode = ReadingMode::PrefixOnly;
  MessagePolicy policy{config};
  Verdict v = Verdict::Accepted;

  CHECK(verdictOf(policy, make("1", "a", "no prefix")) == Verdict::MissingPrefix);
  CHECK(verdictOf(policy, make("2", "b", "!ttsfoo hi")) == Verdict::MissingPrefix);
  CHECK_EQ(policy.evaluate(make("3", "c", "!tts hello"), kNow, v)->text, "Sam says hello");
  CHECK_EQ(policy.evaluate(make("4", "d", "  !TTS   hello"), kNow, v)->text, "Sam says hello");
  CHECK(verdictOf(policy, make("5", "e", "!tts")) == Verdict::NoSpeakableText);
}

TEST(policy_all_chat_ignores_commands_but_accepts_prefix) {
  MessagePolicy policy{PolicyConfig{}};
  Verdict v = Verdict::Accepted;
  CHECK(verdictOf(policy, make("1", "a", "!commands")) == Verdict::Command);
  CHECK_EQ(policy.evaluate(make("2", "b", "!tts hello"), kNow, v)->text, "Sam says hello");
}

TEST(policy_cooldown_is_per_platform_and_author) {
  MessagePolicy policy{PolicyConfig{}};
  CHECK(verdictOf(policy, make("1", "a", "one")) == Verdict::Accepted);
  CHECK(verdictOf(policy, make("2", "a", "two", kNow + 9000), kNow + 9000) == Verdict::OnCooldown);
  CHECK(verdictOf(policy, make("3", "a", "three", kNow + 10'001), kNow + 10'001) == Verdict::Accepted);

  // The same ID on another platform is not the same person.
  ChatMessage youtube = make("4", "a", "four", kNow + 10'002);
  youtube.platform = Platform::YouTube;
  CHECK(verdictOf(policy, youtube, kNow + 10'002) == Verdict::Accepted);

  // A rejected message must not use up the author's cooldown.
  CHECK(verdictOf(policy, make("5", "z", "!cmd")) == Verdict::Command);
  CHECK(verdictOf(policy, make("6", "z", "real")) == Verdict::Accepted);
}

TEST(policy_enforces_message_age) {
  MessagePolicy policy{PolicyConfig{}};
  ChatMessage old = make("1", "a", "stale", kNow - 15'001);
  old.receiptTimeMs = kNow;
  CHECK(verdictOf(policy, old) == Verdict::TooOld);

  // A provider clock ahead of ours falls back to the receipt time.
  ChatMessage skewed = make("2", "b", "fresh", kNow);
  skewed.providerTimeMs = kNow + 60'000;
  CHECK(verdictOf(policy, skewed) == Verdict::Accepted);

  // No provider timestamp at all also uses the receipt time.
  ChatMessage none = make("3", "c", "fresh", kNow);
  none.providerTimeMs = 0;
  CHECK(verdictOf(policy, none) == Verdict::Accepted);
}

TEST(policy_user_rules_use_stable_ids) {
  PolicyConfig ignore;
  ignore.ignoredAuthorIds = {"twitch:a"};
  MessagePolicy ignoring{ignore};
  CHECK(verdictOf(ignoring, make("1", "a", "hi")) == Verdict::IgnoredUser);
  CHECK(verdictOf(ignoring, make("2", "b", "hi")) == Verdict::Accepted);
  ChatMessage sameIdOnYoutube = make("3", "a", "hi");
  sameIdOnYoutube.platform = Platform::YouTube;
  CHECK(verdictOf(ignoring, sameIdOnYoutube) == Verdict::Accepted);

  PolicyConfig allow;
  allow.allowedAuthorIds = {"twitch:a"};
  MessagePolicy allowing{allow};
  CHECK(verdictOf(allowing, make("1", "a", "hi")) == Verdict::Accepted);
  CHECK(verdictOf(allowing, make("2", "b", "hi")) == Verdict::NotAllowed);
}

TEST(policy_skips_known_bots_case_insensitively) {
  MessagePolicy policy{PolicyConfig{}};
  ChatMessage bot = make("1", "a", "hi");
  bot.displayName = "NightBot";
  CHECK(verdictOf(policy, bot) == Verdict::KnownBot);
}

TEST(policy_denied_words_match_whole_words_after_cleanup) {
  PolicyConfig config;
  config.deniedWords = {"Badword", "two words"};
  MessagePolicy policy{config};
  CHECK(verdictOf(policy, make("1", "a", "a badword here")) == Verdict::DeniedWord);
  CHECK(verdictOf(policy, make("2", "b", "BADWORD!")) == Verdict::DeniedWord);
  CHECK(verdictOf(policy, make("3", "c", "these two words")) == Verdict::DeniedWord);
  CHECK(verdictOf(policy, make("4", "d", "notabadwordatall")) == Verdict::Accepted);
  // Evasion through accents and fullwidth letters is folded away first.
  CHECK(verdictOf(policy, make("5", "e", "b\xC3\xA1" "dword")) == Verdict::DeniedWord);
  CHECK(verdictOf(policy, make("6", "f", "\xEF\xBD\x82\xEF\xBD\x81\xEF\xBD\x84word")) == Verdict::DeniedWord);
}

TEST(policy_discards_messages_with_nothing_to_say) {
  MessagePolicy policy{PolicyConfig{}};
  ChatMessage emoteOnly = make("1", "a", "Kappa");
  emoteOnly.emoteSpans = {{0, 5}};
  CHECK(verdictOf(policy, emoteOnly) == Verdict::NoSpeakableText);
  CHECK(verdictOf(policy, make("2", "b", "\xF0\x9F\x98\x80\xF0\x9F\x98\x80")) == Verdict::NoSpeakableText);
  CHECK(verdictOf(policy, make("3", "c", "https://example.com")) == Verdict::NoSpeakableText);
  CHECK(verdictOf(policy, make("4", "d", "")) == Verdict::NoSpeakableText);
  CHECK(verdictOf(policy, make("5", "e", "???")) == Verdict::NoSpeakableText);
}

TEST(policy_emote_spans_track_a_removed_prefix) {
  MessagePolicy policy{PolicyConfig{}};
  ChatMessage message = make("1", "a", "!tts hi Kappa there");
  message.emoteSpans = {{8, 13}};
  Verdict v = Verdict::Accepted;
  CHECK_EQ(policy.evaluate(message, kNow, v)->text, "Sam says hi there");
}

TEST(policy_limits_length_to_both_caps) {
  PolicyConfig config;
  config.msPerChar = 70.0f;
  config.maxUtteranceMs = 8000;
  MessagePolicy policy{config};
  Verdict v = Verdict::Accepted;

  std::string longText;
  for (int i = 0; i < 100; ++i) longText += "word" + std::to_string(i) + " ";
  const auto item = policy.evaluate(make("1", "a", longText), kNow, v);
  CHECK(item.has_value());
  // 8000 ms at 70 ms per character allows 114 characters, tighter than the 160 limit.
  CHECK(item->text.size() <= 114);
  CHECK(item->text.size() > 90);
  CHECK(item->text.back() != ' ');
  CHECK(item->estimatedMs <= 8000);

  // Faster speech fits more text, up to the absolute character limit.
  PolicyConfig fast = config;
  fast.rate = 2.0f;
  MessagePolicy fastPolicy{fast};
  const auto fastItem = fastPolicy.evaluate(make("2", "b", longText), kNow, v);
  CHECK(fastItem->text.size() <= 160);
  CHECK(fastItem->text.size() > 114);
}

TEST(policy_utterance_cap_follows_the_character_limit_and_rate) {
  std::string longText;
  for (int i = 0; i < 100; ++i) longText += "word" + std::to_string(i) + " ";
  PolicyConfig config;
  config.maxChars = 200;
  for (const float rate : {0.5f, 1.0f, 1.35f, 2.0f}) {
    config.rate = rate;
    config.maxUtteranceMs = utteranceCapFor(config);
    MessagePolicy policy{config};
    Verdict v = Verdict::Accepted;
    const auto item = policy.evaluate(make("1", "a", longText), kNow, v);
    CHECK(item->text.size() <= 200);
    CHECK(item->text.size() > 190);  // The whole limit is usable at every speed.
  }
  config.rate = 1.0f;
  CHECK_EQ(utteranceCapFor(config), TimeMs{14000});
  config.maxChars = 40;
  CHECK_EQ(utteranceCapFor(config), kMinUtteranceCapMs);
  config.maxChars = 300;
  config.rate = 0.5f;
  CHECK_EQ(utteranceCapFor(config), kMaxUtteranceCapMs);
}

TEST(policy_deletion_arriving_before_its_message) {
  MessagePolicy policy{PolicyConfig{}};
  policy.noteClear({Platform::Twitch, ClearKind::Message, "chan", "1", kNow}, kNow);
  CHECK(verdictOf(policy, make("1", "a", "gone")) == Verdict::Deleted);
  CHECK(policy.isMessageDeleted(messageKeyOf(Platform::Twitch, "chan", "1"), kNow));
  CHECK(verdictOf(policy, make("2", "b", "kept")) == Verdict::Accepted);
}

TEST(policy_user_and_channel_clears_only_cover_earlier_messages) {
  MessagePolicy users{PolicyConfig{}};
  users.noteClear({Platform::Twitch, ClearKind::User, "chan", "a", kNow}, kNow);
  CHECK(verdictOf(users, make("1", "a", "old", kNow - 500)) == Verdict::Deleted);
  CHECK(verdictOf(users, make("2", "a", "new", kNow + 500), kNow + 500) == Verdict::Accepted);
  CHECK(verdictOf(users, make("3", "b", "other", kNow - 500)) == Verdict::Accepted);

  MessagePolicy channels{PolicyConfig{}};
  channels.noteClear({Platform::Twitch, ClearKind::Channel, "chan", "", kNow}, kNow);
  CHECK(verdictOf(channels, make("1", "a", "old", kNow - 500)) == Verdict::Deleted);
  CHECK(verdictOf(channels, make("2", "b", "new", kNow + 500), kNow + 500) == Verdict::Accepted);
  ChatMessage elsewhere = make("3", "c", "old", kNow - 500);
  elsewhere.channelId = "elsewhere";
  CHECK(verdictOf(channels, elsewhere) == Verdict::Accepted);
}

TEST(policy_settings_can_change_while_running) {
  MessagePolicy policy{PolicyConfig{}};
  Verdict v = Verdict::Accepted;
  CHECK_EQ(policy.evaluate(make("1", "a", "one"), kNow, v)->text, "Sam says one");

  PolicyConfig changed;
  changed.speakName = false;
  changed.mode = ReadingMode::PrefixOnly;
  changed.deniedWords = {"blocked"};
  changed.botNames = {"Somebot"};
  policy.setConfig(changed);

  CHECK(verdictOf(policy, make("2", "b", "no prefix")) == Verdict::MissingPrefix);
  CHECK_EQ(policy.evaluate(make("3", "c", "!tts two"), kNow, v)->text, "two");
  CHECK(verdictOf(policy, make("4", "d", "!tts blocked word")) == Verdict::DeniedWord);
  ChatMessage bot = make("5", "e", "!tts hi");
  bot.displayName = "SOMEBOT";
  CHECK(verdictOf(policy, bot) == Verdict::KnownBot);

  // The old lists are replaced, not added to.
  ChatMessage oldBot = make("6", "f", "!tts hi");
  oldBot.displayName = "nightbot";
  CHECK(verdictOf(policy, oldBot) == Verdict::Accepted);

  // What it remembered is kept, so duplicates are still caught.
  CHECK(verdictOf(policy, make("1", "a", "one")) == Verdict::Duplicate);
}

TEST(policy_cooldown_setting_changes_while_running) {
  MessagePolicy policy{PolicyConfig{}};
  CHECK(verdictOf(policy, make("1", "a", "one")) == Verdict::Accepted);
  CHECK(verdictOf(policy, make("2", "a", "two", kNow + 3000), kNow + 3000) == Verdict::OnCooldown);

  // Shortening it applies to the time already waited.
  PolicyConfig shorter;
  shorter.userCooldownMs = 2000;
  policy.setConfig(shorter);
  CHECK(verdictOf(policy, make("3", "a", "three", kNow + 3000), kNow + 3000) == Verdict::Accepted);

  // Zero turns it off.
  PolicyConfig none;
  none.userCooldownMs = 0;
  policy.setConfig(none);
  CHECK(verdictOf(policy, make("4", "a", "four", kNow + 3000), kNow + 3000) == Verdict::Accepted);
}

TEST(policy_key_cache_is_bounded_and_expires) {
  ExpiringKeyCache cache(4, 1000);
  for (std::uint64_t key = 1; key <= 4; ++key) cache.insert(key, 0);
  CHECK(cache.lookup(1, 10).has_value());
  cache.insert(5, 10);  // Evicts the oldest.
  CHECK(!cache.lookup(1, 10).has_value());
  CHECK(cache.lookup(5, 10).has_value());
  CHECK(!cache.lookup(5, 1011).has_value());  // Past the TTL.
  CHECK(cache.lookup(5, 1010).has_value());
}

TEST(policy_keys_do_not_collide_across_field_boundaries) {
  CHECK(messageKeyOf(Platform::Twitch, "ab", "c") != messageKeyOf(Platform::Twitch, "a", "bc"));
  CHECK(channelKeyOf(Platform::Twitch, "x") != channelKeyOf(Platform::YouTube, "x"));
  CHECK(authorKeyOf(Platform::Twitch, "x") != authorKeyOf(Platform::YouTube, "x"));
}
