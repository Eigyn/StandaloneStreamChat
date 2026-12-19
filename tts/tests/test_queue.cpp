#include "bstts/speech_queue.hpp"
#include "test_harness.hpp"

using namespace bstts;

namespace {

SpeechItem item(std::uint64_t key, Platform platform = Platform::Twitch, TimeMs estimated = 1000,
                TimeMs origin = 0) {
  SpeechItem out;
  out.platform = platform;
  out.messageKey = key;
  out.channelKey = 7;
  out.authorKey = key;
  out.estimatedMs = estimated;
  out.originMs = origin;
  return out;
}

}  // namespace

TEST(queue_count_cap_discards_oldest) {
  SpeechQueue queue{QueueLimits{}};
  for (std::uint64_t key = 1; key <= 5; ++key) queue.push(item(key));
  CHECK_EQ(queue.size(), std::size_t{3});
  CHECK_EQ(queue.overflowDropped(), std::uint64_t{2});
  CHECK_EQ(queue.pop()->messageKey, std::uint64_t{3});
  CHECK_EQ(queue.pop()->messageKey, std::uint64_t{4});
  CHECK_EQ(queue.pop()->messageKey, std::uint64_t{5});
  CHECK(!queue.pop().has_value());
}

TEST(queue_backlog_cap_discards_oldest) {
  SpeechQueue queue{QueueLimits{}};
  queue.push(item(1, Platform::Twitch, 5000));
  queue.push(item(2, Platform::Twitch, 5000));
  CHECK_EQ(queue.size(), std::size_t{2});
  queue.push(item(3, Platform::Twitch, 5000));  // 15 s would exceed the 12 s cap.
  CHECK_EQ(queue.size(), std::size_t{2});
  CHECK_EQ(queue.backlogMs(), TimeMs{10000});
  CHECK_EQ(queue.pop()->messageKey, std::uint64_t{2});
}

TEST(queue_single_item_over_backlog_cap_is_kept) {
  SpeechQueue queue{QueueLimits{}};
  queue.push(item(1, Platform::Twitch, 20000));
  CHECK_EQ(queue.size(), std::size_t{1});
}

TEST(queue_alternates_platforms_and_keeps_arrival_order) {
  QueueLimits limits;
  limits.maxItems = 10;
  limits.maxBacklogMs = 1'000'000;
  SpeechQueue queue{limits};
  queue.push(item(1, Platform::Twitch));
  queue.push(item(2, Platform::Twitch));
  queue.push(item(3, Platform::Twitch));
  queue.push(item(4, Platform::YouTube));
  queue.push(item(5, Platform::YouTube));
  CHECK_EQ(queue.pop()->messageKey, std::uint64_t{1});
  CHECK_EQ(queue.pop()->messageKey, std::uint64_t{4});
  CHECK_EQ(queue.pop()->messageKey, std::uint64_t{2});
  CHECK_EQ(queue.pop()->messageKey, std::uint64_t{5});
  CHECK_EQ(queue.pop()->messageKey, std::uint64_t{3});
}

TEST(queue_takes_turns_across_all_three_platforms) {
  QueueLimits limits;
  limits.maxItems = 10;
  limits.maxBacklogMs = 1'000'000;
  SpeechQueue queue{limits};
  queue.push(item(1, Platform::Kick));
  queue.push(item(2, Platform::Kick));
  queue.push(item(3, Platform::YouTube));
  queue.push(item(4, Platform::Twitch));
  CHECK_EQ(queue.pop()->messageKey, std::uint64_t{4});  // Twitch first on a tie.
  CHECK_EQ(queue.pop()->messageKey, std::uint64_t{3});
  CHECK_EQ(queue.pop()->messageKey, std::uint64_t{1});
  CHECK_EQ(queue.pop()->messageKey, std::uint64_t{2});  // Only Kick is left.
}

TEST(queue_one_busy_platform_cannot_starve_the_other) {
  QueueLimits limits;
  limits.maxItems = 10;
  limits.maxBacklogMs = 1'000'000;
  SpeechQueue queue{limits};
  // Twitch keeps arriving while a single YouTube message waits.
  queue.push(item(1, Platform::Twitch));
  CHECK_EQ(queue.pop()->messageKey, std::uint64_t{1});
  queue.push(item(2, Platform::Twitch));
  queue.push(item(3, Platform::Twitch));
  queue.push(item(4, Platform::YouTube));
  CHECK_EQ(queue.pop()->messageKey, std::uint64_t{4});
}

TEST(queue_expires_by_age) {
  SpeechQueue queue{QueueLimits{}};
  queue.push(item(1, Platform::Twitch, 1000, 0));
  queue.push(item(2, Platform::Twitch, 1000, 5000));
  CHECK_EQ(queue.expire(15000), std::size_t{0});
  CHECK_EQ(queue.expire(15001), std::size_t{1});
  CHECK_EQ(queue.size(), std::size_t{1});
  CHECK_EQ(queue.pop()->messageKey, std::uint64_t{2});
  CHECK_EQ(queue.expiredDropped(), std::uint64_t{1});
}

TEST(queue_removal_by_message_user_channel) {
  SpeechQueue queue{QueueLimits{}};
  queue.push(item(1));
  queue.push(item(2));
  queue.push(item(3));
  CHECK_EQ(queue.removeMessage(2), std::size_t{1});
  CHECK_EQ(queue.removeMessage(2), std::size_t{0});
  CHECK_EQ(queue.removeUser(7, 3), std::size_t{1});
  CHECK_EQ(queue.removeUser(99, 1), std::size_t{0});  // Same author, other channel.
  CHECK_EQ(queue.removeChannel(99), std::size_t{0});
  CHECK_EQ(queue.removeChannel(7), std::size_t{1});
  CHECK(queue.empty());
}

TEST(queue_removes_stale_sessions_for_one_platform) {
  SpeechQueue queue{QueueLimits{}};
  SpeechItem oldTwitch = item(1, Platform::Twitch);
  oldTwitch.sessionGeneration = 1;
  SpeechItem newTwitch = item(2, Platform::Twitch);
  newTwitch.sessionGeneration = 2;
  SpeechItem oldYoutube = item(3, Platform::YouTube);
  oldYoutube.sessionGeneration = 1;
  queue.push(oldTwitch);
  queue.push(newTwitch);
  queue.push(oldYoutube);
  CHECK_EQ(queue.removeStaleSession(Platform::Twitch, 2), std::size_t{1});
  CHECK_EQ(queue.size(), std::size_t{2});
}
