#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "bstts/chat_message.hpp"
#include "bstts/speech_service.hpp"

namespace bstts {

// Deterministic synthetic chat, injected locally. This supplies reproducible load without
// posting anything to a public channel, and drives speech before real connectors exist.
class ReplaySource {
 public:
  struct Config {
    std::uint32_t seed = 0xB5775u;
    float messagesPerSecond = 0.2f;
    float youtubeShare = 0.5f;      // Fraction of messages attributed to YouTube.
    float duplicateChance = 0.0f;   // Redelivers the previous message.
    float deleteChance = 0.0f;      // Sends a deletion for a recent message.
    std::uint32_t authorCount = 8;
    std::uint32_t maxPerPump = 256;  // Bounds one call after a long gap.
  };

  explicit ReplaySource(const Config& config, TimeMs startMs = 0);

  // Delivers everything due by now.
  void pump(TimeMs now, SpeechService& service);

  // Forgets anything that came due, so that resuming after a pause does not burst to catch up.
  void skipTo(TimeMs now) noexcept {
    if (nextAtMs_ < now) nextAtMs_ = now;
  }

  std::uint64_t delivered() const noexcept { return delivered_; }

 private:
  float nextFloat() noexcept;
  std::uint32_t nextU32() noexcept;
  ChatMessage makeMessage(TimeMs now);

  Config config_;
  std::uint64_t state_;
  TimeMs nextAtMs_;
  std::uint64_t counter_ = 0;
  std::uint64_t delivered_ = 0;
  ChatMessage last_;
  bool hasLast_ = false;
};

}  // namespace bstts
