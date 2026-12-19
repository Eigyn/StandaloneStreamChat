#include "bstts/message_policy.hpp"

#include <algorithm>
#include <cmath>

namespace bstts {
namespace {

constexpr std::uint64_t kFnvPrime = 0x100000001B3ull;

std::uint64_t mixSeparated(std::uint64_t hash, std::string_view text) noexcept {
  hash = fnv1a(text, hash);
  // A separator keeps ("ab","c") and ("a","bc") from producing the same key.
  hash ^= 0xFF;
  return hash * kFnvPrime;
}

std::uint64_t platformSeed(Platform platform) noexcept {
  return (0xCBF29CE484222325ull ^ (static_cast<std::uint64_t>(platform) + 1)) * kFnvPrime;
}

bool isWordChar(char c) noexcept {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

// Whole-word match, so denying "ass" does not reject "class". Both inputs are lowercase.
bool containsWord(std::string_view haystack, std::string_view word) noexcept {
  if (word.empty()) return false;
  std::size_t at = 0;
  while ((at = haystack.find(word, at)) != std::string_view::npos) {
    const bool startOk = at == 0 || !isWordChar(haystack[at - 1]);
    const std::size_t end = at + word.size();
    const bool endOk = end == haystack.size() || !isWordChar(haystack[end]);
    if (startOk && endOk) return true;
    ++at;
  }
  return false;
}

std::string_view trimLeft(std::string_view text) noexcept {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
  return text;
}

// Returns true and the remaining text if the message begins with the prefix as its own word.
bool stripPrefix(std::string_view text, std::string_view prefixLower, std::string_view& rest) {
  if (prefixLower.empty() || text.size() < prefixLower.size()) return false;
  if (asciiLower(text.substr(0, prefixLower.size())) != prefixLower) return false;
  const std::string_view after = text.substr(prefixLower.size());
  if (!after.empty() && after.front() != ' ' && after.front() != '\t') return false;
  rest = trimLeft(after);
  return true;
}

std::string lowered(std::string_view text) { return asciiLower(text); }

std::string qualifiedAuthorId(Platform platform, std::string_view authorId) {
  std::string out = platform == Platform::Twitch    ? "twitch:"
                    : platform == Platform::YouTube ? "youtube:"
                                                    : "kick:";
  out.append(authorId);
  return out;
}

}  // namespace

std::uint64_t fnv1a(std::string_view text, std::uint64_t seed) noexcept {
  std::uint64_t hash = seed;
  for (const char c : text) {
    hash ^= static_cast<unsigned char>(c);
    hash *= kFnvPrime;
  }
  return hash;
}

std::uint64_t channelKeyOf(Platform platform, std::string_view channelId) noexcept {
  return mixSeparated(platformSeed(platform), channelId);
}

std::uint64_t messageKeyOf(Platform platform, std::string_view channelId,
                           std::string_view messageId) noexcept {
  return mixSeparated(channelKeyOf(platform, channelId), messageId);
}

std::uint64_t authorKeyOf(Platform platform, std::string_view authorId) noexcept {
  return mixSeparated(platformSeed(platform) ^ 0xA5A5A5A5A5A5A5A5ull, authorId);
}

ExpiringKeyCache::ExpiringKeyCache(std::size_t capacity, TimeMs ttlMs)
    : entries_(capacity), ttlMs_(ttlMs) {}

std::optional<TimeMs> ExpiringKeyCache::lookup(std::uint64_t key, TimeMs now) const noexcept {
  // A linear scan over a small fixed table costs well under a microsecond here and,
  // unlike a hash map, cannot allocate or be degraded by adversarial keys.
  for (const Entry& entry : entries_) {
    if (entry.used && entry.key == key && now - entry.time <= ttlMs_) return entry.time;
  }
  return std::nullopt;
}

void ExpiringKeyCache::insert(std::uint64_t key, TimeMs now) noexcept {
  for (Entry& entry : entries_) {
    if (entry.used && entry.key == key) {
      entry.time = now;
      return;
    }
  }
  entries_[next_] = Entry{key, now, true};
  next_ = (next_ + 1) % entries_.size();
}

MessagePolicy::MessagePolicy(PolicyConfig config)
    : // Large enough to outlast the message age limit at the 100 messages/second
      // overload rate: anything evicted from here is already too old to be spoken.
      seen_(2048, 60'000),
      cooldowns_(512, config.userCooldownMs),
      deletedMessages_(128, 60'000),
      clearedUsers_(64, 60'000),
      clearedChannels_(8, 60'000) {
  setConfig(std::move(config));
}

void MessagePolicy::setConfig(PolicyConfig config) {
  config_ = std::move(config);
  prefixLower_ = lowered(config_.ttsPrefix);
  botNamesLower_.clear();
  for (const std::string& name : config_.botNames) botNamesLower_.push_back(lowered(name));
  deniedWordsLower_.clear();
  for (const std::string& word : config_.deniedWords) deniedWordsLower_.push_back(lowered(word));
  cooldowns_.setTtl(config_.userCooldownMs);
}

std::optional<SpeechItem> MessagePolicy::evaluate(const ChatMessage& message, TimeMs now,
                                                  Verdict& verdict) {
  std::optional<SpeechItem> item = decide(message, now, verdict);
  ++counts_[static_cast<std::size_t>(verdict)];
  return item;
}

std::optional<SpeechItem> MessagePolicy::decide(const ChatMessage& message, TimeMs now,
                                                Verdict& verdict) {
  const std::uint64_t messageKey =
      messageKeyOf(message.platform, message.channelId, message.messageId);
  if (seen_.lookup(messageKey, now)) {
    verdict = Verdict::Duplicate;
    return std::nullopt;
  }
  seen_.insert(messageKey, now);

  const std::uint64_t channelKey = channelKeyOf(message.platform, message.channelId);
  const std::uint64_t authorKey = authorKeyOf(message.platform, message.authorId);
  const TimeMs origin = message.originTimeMs();

  if (deletedMessages_.lookup(messageKey, now)) {
    verdict = Verdict::Deleted;
    return std::nullopt;
  }
  // A clear only covers messages sent before it. A person may keep chatting afterward.
  const auto channelCleared = clearedChannels_.lookup(channelKey, now);
  const auto userCleared = clearedUsers_.lookup(channelKey ^ authorKey, now);
  if ((channelCleared && origin <= *channelCleared) || (userCleared && origin <= *userCleared)) {
    verdict = Verdict::Deleted;
    return std::nullopt;
  }

  if (now - origin > config_.maxAgeMs) {
    verdict = Verdict::TooOld;
    return std::nullopt;
  }

  if (!config_.ignoredAuthorIds.empty() || !config_.allowedAuthorIds.empty()) {
    const std::string qualified = qualifiedAuthorId(message.platform, message.authorId);
    const auto contains = [&](const std::vector<std::string>& ids) {
      return std::find(ids.begin(), ids.end(), qualified) != ids.end();
    };
    if (contains(config_.ignoredAuthorIds)) {
      verdict = Verdict::IgnoredUser;
      return std::nullopt;
    }
    if (!config_.allowedAuthorIds.empty() && !contains(config_.allowedAuthorIds)) {
      verdict = Verdict::NotAllowed;
      return std::nullopt;
    }
  }

  const std::string nameLower = lowered(message.displayName);
  if (std::find(botNamesLower_.begin(), botNamesLower_.end(), nameLower) != botNamesLower_.end()) {
    verdict = Verdict::KnownBot;
    return std::nullopt;
  }

  std::string_view body = trimLeft(message.rawText);
  std::string_view afterPrefix;
  const bool hasPrefix = stripPrefix(body, prefixLower_, afterPrefix);
  if (hasPrefix) {
    body = afterPrefix;
  } else if (config_.mode == ReadingMode::PrefixOnly) {
    verdict = Verdict::MissingPrefix;
    return std::nullopt;
  } else if (!body.empty() && body.front() == '!') {
    verdict = Verdict::Command;
    return std::nullopt;
  }

  if (config_.userCooldownMs > 0 && cooldowns_.lookup(authorKey, now)) {
    verdict = Verdict::OnCooldown;
    return std::nullopt;
  }

  // Emote spans index the raw text, so they only apply when no prefix was removed.
  static const std::vector<ByteSpan> kNoSpans;
  const std::size_t bodyOffset = static_cast<std::size_t>(body.data() - message.rawText.data());
  std::vector<ByteSpan> shifted;
  if (!message.emoteSpans.empty()) {
    shifted.reserve(message.emoteSpans.size());
    for (const ByteSpan& span : message.emoteSpans) {
      if (span.begin >= bodyOffset && span.end >= span.begin) {
        shifted.push_back({static_cast<std::uint32_t>(span.begin - bodyOffset),
                           static_cast<std::uint32_t>(span.end - bodyOffset)});
      }
    }
  }
  const std::string spoken = foldToSpeechAscii(
      cleanChatText(body, shifted.empty() ? kNoSpans : shifted, config_.cleanup));
  if (!hasSpeakableContent(spoken)) {
    verdict = Verdict::NoSpeakableText;
    return std::nullopt;
  }

  if (!deniedWordsLower_.empty()) {
    const std::string lower = lowered(spoken);
    for (const std::string& word : deniedWordsLower_) {
      if (containsWord(lower, word)) {
        verdict = Verdict::DeniedWord;
        return std::nullopt;
      }
    }
  }

  std::string line;
  if (config_.speakName) {
    const std::string name = speakableDisplayName(message.displayName);
    if (!name.empty()) {
      line = name;
      if (config_.speakPlatform) {
        line += " on ";
        line += platformName(message.platform);
      }
      line += " says ";
    }
  }

  // The utterance cap can be tighter than the character limit, such as at a slow rate.
  const float charsForCap = static_cast<float>(config_.maxUtteranceMs) * config_.rate /
                            std::max(config_.msPerChar, 1.0f);
  const std::size_t limit =
      std::min(config_.maxChars, static_cast<std::size_t>(std::max(charsForCap, 1.0f)));
  const std::size_t room = limit > line.size() ? limit - line.size() : 0;
  const std::string fitted = truncateAtWordBoundary(spoken, room);
  if (!hasSpeakableContent(fitted)) {
    verdict = Verdict::NoSpeakableText;
    return std::nullopt;
  }
  line += fitted;

  cooldowns_.insert(authorKey, now);

  SpeechItem item;
  item.platform = message.platform;
  item.messageKey = messageKey;
  item.channelKey = channelKey;
  item.authorKey = authorKey;
  item.originMs = origin;
  const float estimate = static_cast<float>(line.size()) * config_.msPerChar / config_.rate;
  item.estimatedMs = std::min<TimeMs>(config_.maxUtteranceMs, static_cast<TimeMs>(std::lround(estimate)));
  item.sessionGeneration = message.sessionGeneration;
  item.text = std::move(line);
  verdict = Verdict::Accepted;
  return item;
}

TimeMs utteranceCapFor(const PolicyConfig& config) noexcept {
  const float wanted = static_cast<float>(config.maxChars) * config.msPerChar / std::max(config.rate, 0.1f);
  return std::clamp(static_cast<TimeMs>(std::ceil(wanted)), kMinUtteranceCapMs, kMaxUtteranceCapMs);
}

void MessagePolicy::noteClear(const ChatClearEvent& event, TimeMs now) noexcept {
  const std::uint64_t channelKey = channelKeyOf(event.platform, event.channelId);
  switch (event.kind) {
    case ClearKind::Message:
      deletedMessages_.insert(messageKeyOf(event.platform, event.channelId, event.targetId), now);
      break;
    case ClearKind::User:
      clearedUsers_.insert(channelKey ^ authorKeyOf(event.platform, event.targetId), now);
      break;
    case ClearKind::Channel:
      clearedChannels_.insert(channelKey, now);
      break;
  }
}

bool MessagePolicy::isMessageDeleted(std::uint64_t messageKey, TimeMs now) const noexcept {
  return deletedMessages_.lookup(messageKey, now).has_value();
}

}  // namespace bstts
