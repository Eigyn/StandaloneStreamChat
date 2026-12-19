#include "bstts/replay.hpp"

#include <algorithm>
#include <cmath>

namespace bstts {
namespace {

constexpr const char* kLines[] = {
    "that was an insane combo",
    "how are you hitting those streams",
    "can you play the fast one next",
    "hello from the back of the room",
    "the third section feels off beat",
    "what saber colors are you using",
    "nice full combo on that last map",
    "is this map on expert plus",
    "good luck on the next song",
    "that reset was so clean",
    "lol lol lol lol lol",
    "sooooooo gooooood",
    "check this out https://example.com/not-a-real-link right now",
    "!commands",
};

constexpr const char* kNames[] = {
    "Nightbird", "PixelPanda42", "Sam", "MapperMoose", "Cool_Guy", "Riley", "Quinn", "Ash",
};

}  // namespace

ReplaySource::ReplaySource(const Config& config, TimeMs startMs)
    : config_(config),
      state_(static_cast<std::uint64_t>(config.seed) * 0x9E3779B97F4A7C15ull + 1),
      nextAtMs_(startMs) {}

std::uint32_t ReplaySource::nextU32() noexcept {
  // xorshift64*. Implemented here because standard distributions differ between
  // library implementations, and a replay has to produce identical input everywhere.
  state_ ^= state_ >> 12;
  state_ ^= state_ << 25;
  state_ ^= state_ >> 27;
  return static_cast<std::uint32_t>((state_ * 0x2545F4914F6CDD1Dull) >> 32);
}

float ReplaySource::nextFloat() noexcept {
  return static_cast<float>(nextU32() >> 8) / static_cast<float>(1u << 24);
}

ChatMessage ReplaySource::makeMessage(TimeMs now) {
  ChatMessage message;
  message.platform = nextFloat() < config_.youtubeShare ? Platform::YouTube : Platform::Twitch;
  message.channelId = message.platform == Platform::Twitch ? "replay-channel" : "replay-live-chat";
  message.messageId = "r" + std::to_string(++counter_);

  const std::uint32_t author = nextU32() % std::max<std::uint32_t>(config_.authorCount, 1);
  const std::size_t nameCount = std::size(kNames);
  message.authorId = "author" + std::to_string(author);
  message.displayName = kNames[author % nameCount];

  message.rawText = kLines[nextU32() % std::size(kLines)];
  message.receiptTimeMs = now;
  message.providerTimeMs = now;
  return message;
}

void ReplaySource::pump(TimeMs now, SpeechService& service) {
  if (config_.messagesPerSecond <= 0.0f) return;
  const float intervalMs = 1000.0f / config_.messagesPerSecond;

  std::uint32_t budget = config_.maxPerPump;
  while (nextAtMs_ <= now && budget-- > 0) {
    nextAtMs_ += std::max<TimeMs>(1, std::lround(intervalMs));

    if (hasLast_ && nextFloat() < config_.deleteChance) {
      ChatClearEvent clear;
      clear.platform = last_.platform;
      clear.kind = ClearKind::Message;
      clear.channelId = last_.channelId;
      clear.targetId = last_.messageId;
      clear.timeMs = now;
      service.submitClear(std::move(clear));
    }

    if (hasLast_ && nextFloat() < config_.duplicateChance) {
      ChatMessage copy = last_;
      copy.receiptTimeMs = now;
      copy.sessionGeneration = service.sessionGeneration(copy.platform);
      service.submit(std::move(copy));
      ++delivered_;
      continue;
    }

    last_ = makeMessage(now);
    // Counts as part of the current session, or it would be dropped as left over from an old one.
    last_.sessionGeneration = service.sessionGeneration(last_.platform);
    hasLast_ = true;
    service.submit(last_);
    ++delivered_;
  }
  // After a long stall, resume at the current time rather than bursting to catch up.
  if (nextAtMs_ < now) nextAtMs_ = now;
}

}  // namespace bstts
