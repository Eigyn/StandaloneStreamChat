#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "bstts/chat_message.hpp"

namespace bstts {

struct QueueLimits {
  std::size_t maxItems = 3;
  TimeMs maxBacklogMs = 12000;
  TimeMs maxAgeMs = 15000;
};

// Bounded text-only speech queue with fair platform scheduling. Not thread-safe; owned
// by the speech worker. With so few entries a flat vector is both simplest and fastest.
class SpeechQueue {
 public:
  explicit SpeechQueue(QueueLimits limits);

  // Applies from the next push or expire.
  void setLimits(QueueLimits limits) noexcept { limits_ = limits; }
  const QueueLimits& limits() const noexcept { return limits_; }

  // Always accepts the new item, then discards the oldest pending work until the
  // limits hold again, so a flood favors the most recent messages.
  void push(SpeechItem item);

  // Takes turns between nonempty platforms, keeping each platform's arrival order.
  std::optional<SpeechItem> pop();

  // Removes items past the age limit and returns how many.
  std::size_t expire(TimeMs now);

  std::size_t removeMessage(std::uint64_t messageKey);
  std::size_t removeUser(std::uint64_t channelKey, std::uint64_t authorKey);
  std::size_t removeChannel(std::uint64_t channelKey);
  std::size_t removeStaleSession(Platform platform, std::uint32_t currentGeneration);
  std::size_t clear();

  std::size_t size() const noexcept { return items_.size(); }
  bool empty() const noexcept { return items_.empty(); }
  TimeMs backlogMs() const noexcept;

  std::uint64_t overflowDropped() const noexcept { return overflowDropped_; }
  std::uint64_t expiredDropped() const noexcept { return expiredDropped_; }

 private:
  template <typename Pred>
  std::size_t removeIf(Pred pred);

  QueueLimits limits_;
  std::vector<SpeechItem> items_;  // Arrival order.
  Platform lastServed_ = Platform::Kick;  // So Twitch is served first on a tie.
  std::uint64_t overflowDropped_ = 0;
  std::uint64_t expiredDropped_ = 0;
};

}  // namespace bstts
