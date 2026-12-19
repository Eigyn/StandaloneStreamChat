#include "bstts/speech_queue.hpp"

#include <algorithm>

namespace bstts {

SpeechQueue::SpeechQueue(QueueLimits limits) : limits_(limits) {
  items_.reserve(limits_.maxItems + 1);
}

template <typename Pred>
std::size_t SpeechQueue::removeIf(Pred pred) {
  const auto end = std::remove_if(items_.begin(), items_.end(), pred);
  const auto removed = static_cast<std::size_t>(items_.end() - end);
  items_.erase(end, items_.end());
  return removed;
}

TimeMs SpeechQueue::backlogMs() const noexcept {
  TimeMs total = 0;
  for (const SpeechItem& item : items_) total += item.estimatedMs;
  return total;
}

void SpeechQueue::push(SpeechItem item) {
  items_.push_back(std::move(item));
  while (items_.size() > limits_.maxItems ||
         (items_.size() > 1 && backlogMs() > limits_.maxBacklogMs)) {
    items_.erase(items_.begin());
    ++overflowDropped_;
  }
}

std::optional<SpeechItem> SpeechQueue::pop() {
  if (items_.empty()) return std::nullopt;
  // The first platform after the last one served that has something waiting.
  auto chosen = items_.end();
  for (std::size_t step = 1; step <= kPlatformCount && chosen == items_.end(); ++step) {
    const auto preferred =
        static_cast<Platform>((static_cast<std::size_t>(lastServed_) + step) % kPlatformCount);
    chosen = std::find_if(items_.begin(), items_.end(),
                          [&](const SpeechItem& item) { return item.platform == preferred; });
  }
  if (chosen == items_.end()) chosen = items_.begin();
  SpeechItem item = std::move(*chosen);
  items_.erase(chosen);
  lastServed_ = item.platform;
  return item;
}

std::size_t SpeechQueue::expire(TimeMs now) {
  const std::size_t removed =
      removeIf([&](const SpeechItem& item) { return now - item.originMs > limits_.maxAgeMs; });
  expiredDropped_ += removed;
  return removed;
}

std::size_t SpeechQueue::removeMessage(std::uint64_t messageKey) {
  return removeIf([&](const SpeechItem& item) { return item.messageKey == messageKey; });
}

std::size_t SpeechQueue::removeUser(std::uint64_t channelKey, std::uint64_t authorKey) {
  return removeIf([&](const SpeechItem& item) {
    return item.channelKey == channelKey && item.authorKey == authorKey;
  });
}

std::size_t SpeechQueue::removeChannel(std::uint64_t channelKey) {
  return removeIf([&](const SpeechItem& item) { return item.channelKey == channelKey; });
}

std::size_t SpeechQueue::removeStaleSession(Platform platform, std::uint32_t currentGeneration) {
  return removeIf([&](const SpeechItem& item) {
    return item.platform == platform && item.sessionGeneration != currentGeneration;
  });
}

std::size_t SpeechQueue::clear() {
  const std::size_t removed = items_.size();
  items_.clear();
  return removed;
}

}  // namespace bstts
