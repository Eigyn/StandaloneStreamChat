#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "bstts/chat_message.hpp"
#include "bstts/text_normalizer.hpp"

namespace bstts {

// The least and most time one utterance may take (see utteranceCapFor).
inline constexpr TimeMs kMinUtteranceCapMs = 8000;
inline constexpr TimeMs kMaxUtteranceCapMs = 30000;

enum class ReadingMode : std::uint8_t { AllChat, PrefixOnly };

// Defaults from docs/PLAN.md section 7. Calibrated against the Quest 3 voice benchmark,
// where English speech came out at 67-81 ms per character.
struct PolicyConfig {
  ReadingMode mode = ReadingMode::AllChat;
  std::string ttsPrefix = "!tts";
  bool speakName = true;
  bool speakPlatform = false;
  std::size_t maxChars = 160;
  TimeMs maxUtteranceMs = kMinUtteranceCapMs;
  float msPerChar = 70.0f;
  float rate = 1.0f;
  TimeMs maxAgeMs = 15000;
  TimeMs userCooldownMs = 10000;
  std::vector<std::string> ignoredAuthorIds;  // "twitch:123" or "youtube:UCabc".
  std::vector<std::string> allowedAuthorIds;  // Empty means everyone is allowed.
  std::vector<std::string> botNames = {"nightbot", "streamelements", "streamlabs",
                                       "moobot",   "fossabot",       "wizebot"};
  std::vector<std::string> deniedWords;
  CleanupOptions cleanup;
};

// A maxUtteranceMs that lets maxChars of ordinary text finish at the configured rate, within
// the limits above. Numbers and symbols take about five times as long to say, so without a
// cap a short line of them could hold the speech for over a minute.
TimeMs utteranceCapFor(const PolicyConfig& config) noexcept;

enum class Verdict : std::uint8_t {
  Accepted,
  Duplicate,
  Deleted,
  TooOld,
  IgnoredUser,
  KnownBot,
  NotAllowed,
  Command,
  MissingPrefix,
  OnCooldown,
  NoSpeakableText,
  DeniedWord,
  Count_,
};
using VerdictCounts = std::array<std::uint64_t, static_cast<std::size_t>(Verdict::Count_)>;

std::uint64_t fnv1a(std::string_view text, std::uint64_t seed = 0xCBF29CE484222325ull) noexcept;
std::uint64_t channelKeyOf(Platform platform, std::string_view channelId) noexcept;
std::uint64_t messageKeyOf(Platform platform, std::string_view channelId,
                           std::string_view messageId) noexcept;
std::uint64_t authorKeyOf(Platform platform, std::string_view authorId) noexcept;

// Fixed-capacity cache of recently seen keys. It allocates once and evicts in ring order,
// so a chat flood cannot grow it, only shorten how far back it remembers.
class ExpiringKeyCache {
 public:
  ExpiringKeyCache(std::size_t capacity, TimeMs ttlMs);
  std::optional<TimeMs> lookup(std::uint64_t key, TimeMs now) const noexcept;
  void insert(std::uint64_t key, TimeMs now) noexcept;
  void setTtl(TimeMs ttlMs) noexcept { ttlMs_ = ttlMs; }

 private:
  struct Entry {
    std::uint64_t key = 0;
    TimeMs time = 0;
    bool used = false;
  };
  std::vector<Entry> entries_;
  std::size_t next_ = 0;
  TimeMs ttlMs_;
};

// Decides whether a chat message gets spoken, and how. Chat text is only ever data here:
// it never reaches settings, native commands, markup parsing or URL fetching.
// Not thread-safe. Owned by the speech worker.
class MessagePolicy {
 public:
  explicit MessagePolicy(PolicyConfig config);

  const PolicyConfig& config() const noexcept { return config_; }

  // Applies changed settings. What it remembers (duplicates, deletions, cooldowns) is kept.
  void setConfig(PolicyConfig config);

  // Cheap checks run first, so most of a flood is rejected before any text processing.
  std::optional<SpeechItem> evaluate(const ChatMessage& message, TimeMs now, Verdict& verdict);

  // Records a deletion, including for messages that have not arrived yet.
  void noteClear(const ChatClearEvent& event, TimeMs now) noexcept;
  bool isMessageDeleted(std::uint64_t messageKey, TimeMs now) const noexcept;

  const VerdictCounts& counts() const noexcept { return counts_; }

 private:
  std::optional<SpeechItem> decide(const ChatMessage& message, TimeMs now, Verdict& verdict);

  PolicyConfig config_;
  std::string prefixLower_;
  std::vector<std::string> botNamesLower_;
  std::vector<std::string> deniedWordsLower_;
  ExpiringKeyCache seen_;
  ExpiringKeyCache cooldowns_;
  ExpiringKeyCache deletedMessages_;
  ExpiringKeyCache clearedUsers_;
  ExpiringKeyCache clearedChannels_;
  VerdictCounts counts_{};
};

}  // namespace bstts
