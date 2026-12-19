#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bstts {

// Monotonic milliseconds. Connectors translate provider wall-clock timestamps onto
// this timeline when a message arrives.
using TimeMs = std::int64_t;

enum class Platform : std::uint8_t { Twitch = 0, YouTube = 1, Kick = 2 };
inline constexpr std::size_t kPlatformCount = 3;

constexpr const char* platformName(Platform platform) noexcept {
  switch (platform) {
    case Platform::Twitch:
      return "Twitch";
    case Platform::YouTube:
      return "YouTube";
    case Platform::Kick:
      break;
  }
  return "Kick";
}

// Roles are deliberately kept per platform. A YouTube channel member is not the same
// thing as a paying Twitch subscriber, so they do not share a flag.
namespace role {
inline constexpr std::uint32_t kBroadcaster = 1u << 0;
inline constexpr std::uint32_t kModerator = 1u << 1;
inline constexpr std::uint32_t kTwitchVip = 1u << 2;
inline constexpr std::uint32_t kTwitchSubscriber = 1u << 3;
inline constexpr std::uint32_t kYouTubeMember = 1u << 4;
}  // namespace role

// Half-open byte range within ChatMessage::rawText.
struct ByteSpan {
  std::uint32_t begin = 0;
  std::uint32_t end = 0;
};

struct ChatMessage {
  Platform platform = Platform::Twitch;
  std::string channelId;    // Twitch broadcaster ID or YouTube live chat ID.
  std::string messageId;    // Provider-issued; part of the deduplication key.
  std::string authorId;     // Stable. User rules use this because names can change.
  std::string displayName;
  std::string rawText;
  std::vector<ByteSpan> emoteSpans;  // From platform text fragments, where available.
  std::uint32_t roles = 0;
  TimeMs providerTimeMs = 0;  // 0 when the provider gave no usable timestamp.
  TimeMs receiptTimeMs = 0;
  std::uint32_t sessionGeneration = 0;

  // The time used for age limits. A provider timestamp from the future indicates
  // clock skew, so the receipt time is used instead.
  TimeMs originTimeMs() const noexcept {
    return providerTimeMs > 0 && providerTimeMs <= receiptTimeMs ? providerTimeMs : receiptTimeMs;
  }
};

enum class ClearKind : std::uint8_t {
  Message,  // targetId is a message ID.
  User,     // targetId is an author ID.
  Channel,  // targetId is ignored.
};

struct ChatClearEvent {
  Platform platform = Platform::Twitch;
  ClearKind kind = ClearKind::Message;
  std::string channelId;
  std::string targetId;
  TimeMs timeMs = 0;
};

// A message that passed policy. Holds text only: audio is never queued in advance.
struct SpeechItem {
  Platform platform = Platform::Twitch;
  std::uint64_t messageKey = 0;
  std::uint64_t channelKey = 0;
  std::uint64_t authorKey = 0;
  std::string text;  // Plain ASCII, safe to give to the engine.
  TimeMs originMs = 0;
  TimeMs estimatedMs = 0;
  std::uint32_t sessionGeneration = 0;
};

}  // namespace bstts
