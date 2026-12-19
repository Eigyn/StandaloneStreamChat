#include <chrono>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "bstts/replay.hpp"
#include "bstts/speech_service.hpp"
#include "test_harness.hpp"

using namespace bstts;

namespace {

struct FakeClock {
  static inline TimeMs now = 1000;
  static TimeMs read() noexcept { return now; }
};

// Generates predictable output at 1 kHz, so one sample is one millisecond of speech.
class FakeEngine final : public ITtsEngine {
 public:
  bool initialize() override { return initResult; }
  int sampleRate() const noexcept override { return 1000; }
  const char* name() const noexcept override { return "fake"; }

  SynthStatus synthesize(const char* text, const SynthOptions& options, ISampleSink& sink) override {
    spoken.emplace_back(text);
    lastRate = options.rate;
    if (forceFailure) return SynthStatus::Failed;
    const std::size_t total = std::strlen(text) * samplesPerChar;
    std::vector<std::int16_t> chunk(50, 1000);
    std::size_t index = 0;
    for (std::size_t sent = 0; sent < total; sent += chunk.size(), ++index) {
      if (onChunk) onChunk(index);
      if (!sink.onSamples(chunk.data(), std::min(chunk.size(), total - sent))) {
        return SynthStatus::Cancelled;
      }
    }
    return SynthStatus::Ok;
  }

  bool initResult = true;
  bool forceFailure = false;
  float lastRate = 0.0f;
  std::size_t samplesPerChar = 10;
  std::function<void(std::size_t)> onChunk;
  std::vector<std::string> spoken;
};

struct Rig {
  explicit Rig(ServiceConfig config = {}, std::size_t capacity = 8000)
      : output(capacity, 1), service(std::move(config), engine, output, &FakeClock::read) {
    FakeClock::now = 1000;
    service.initializeEngine();
  }

  ChatMessage message(std::string text, Platform platform = Platform::Twitch) {
    ChatMessage m;
    m.platform = platform;
    m.channelId = "chan";
    m.messageId = "m" + std::to_string(++counter);
    m.authorId = "a" + std::to_string(counter);
    m.displayName = "Sam";
    m.rawText = std::move(text);
    m.receiptTimeMs = FakeClock::now;
    m.providerTimeMs = FakeClock::now;
    return m;
  }

  void say(std::string text) { service.submit(message(std::move(text))); }
  void step() { service.step(FakeClock::now); }
  void advance(TimeMs ms) {
    FakeClock::now += ms;
    step();
  }
  void render(std::size_t frames) {
    std::vector<float> buffer(frames);
    output.render(buffer.data(), frames, 1);
  }
  // Plays the current utterance to its end and lets the worker notice.
  void finishCurrent() {
    for (int i = 0; i < 200 && service.canSkip(); ++i) {
      render(1000);
      FakeClock::now += 10;
      step();
    }
  }

  FakeEngine engine;
  SpeechOutput output;
  SpeechService service;
  int counter = 0;
};

constexpr const char* kFirst = "Sam says first";

}  // namespace

TEST(service_speaks_a_message_through_to_completion) {
  Rig rig;
  rig.say("first");
  rig.step();
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{1});
  CHECK_EQ(rig.engine.spoken[0], kFirst);
  CHECK(rig.service.canSkip());

  rig.finishCurrent();
  CHECK(!rig.service.canSkip());
  CHECK_EQ(rig.service.stats().spoken, std::uint64_t{1});
  CHECK_EQ(rig.output.framesAdvanced(), std::uint64_t{140});
}

TEST(service_waits_for_the_gap_between_utterances) {
  Rig rig;
  rig.say("first");
  rig.say("second");
  rig.step();
  rig.finishCurrent();
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{1});

  rig.advance(1900);
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{1});
  rig.advance(200);
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{2});
}

TEST(service_only_ever_synthesizes_one_message_ahead_of_nothing) {
  // The backlog is text only: nothing beyond the current utterance gets synthesized.
  Rig rig;
  rig.say("first");
  rig.say("second");
  rig.say("third");
  for (int i = 0; i < 20; ++i) rig.advance(100);
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{1});
  CHECK_EQ(rig.service.queuedCount(), std::uint32_t{2});
}

TEST(service_pause_holds_position_and_resume_continues) {
  Rig rig;
  rig.say("first");
  rig.step();
  rig.render(50);
  const std::uint64_t before = rig.output.framesAdvanced();
  CHECK_EQ(before, std::uint64_t{50});

  rig.service.setUserPaused(true);
  rig.render(1);  // The fade to silence.
  const std::uint64_t held = rig.output.framesAdvanced();
  rig.render(500);
  rig.advance(5000);
  CHECK_EQ(rig.output.framesAdvanced(), held);
  CHECK(rig.service.canSkip());

  rig.service.setUserPaused(false);
  rig.finishCurrent();
  CHECK_EQ(rig.output.framesAdvanced(), std::uint64_t{140});
  CHECK_EQ(rig.service.stats().spoken, std::uint64_t{1});
  CHECK_EQ(rig.service.stats().cancelled, std::uint64_t{0});
}

TEST(service_pause_blocks_new_utterances) {
  Rig rig;
  rig.service.setUserPaused(true);
  rig.say("first");
  for (int i = 0; i < 10; ++i) rig.advance(500);
  CHECK(rig.engine.spoken.empty());
  CHECK_EQ(rig.service.queuedCount(), std::uint32_t{1});

  rig.service.setUserPaused(false);
  rig.step();
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{1});
}

TEST(service_pending_expires_during_pause_but_held_current_survives) {
  Rig rig;
  rig.say("first");
  rig.step();
  rig.say("second");
  rig.step();
  CHECK_EQ(rig.service.queuedCount(), std::uint32_t{1});
  rig.render(20);

  rig.service.setUserPaused(true);
  rig.advance(16000);  // Past the 15 second age limit.
  CHECK_EQ(rig.service.queuedCount(), std::uint32_t{0});
  CHECK_EQ(rig.service.stats().expiredDropped, std::uint64_t{1});
  CHECK(rig.service.canSkip());

  rig.service.setUserPaused(false);
  rig.finishCurrent();
  CHECK_EQ(rig.service.stats().spoken, std::uint64_t{1});
  rig.advance(3000);
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{1});
}

TEST(service_skip_while_paused_stays_paused) {
  Rig rig;
  rig.say("first");
  rig.step();
  rig.say("second");
  rig.step();
  rig.render(20);
  rig.service.setUserPaused(true);
  rig.render(10);

  rig.service.skip();
  rig.render(10);
  rig.advance(3000);
  CHECK(!rig.service.canSkip());
  CHECK(rig.service.isUserPaused());
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{1});  // The next one must not start.
  CHECK_EQ(rig.service.stats().cancelled, std::uint64_t{1});

  rig.service.setUserPaused(false);
  rig.step();
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{2});
}

TEST(service_skip_starts_next_immediately_when_allowed) {
  Rig rig;
  rig.say("first");
  rig.step();
  rig.say("second");
  rig.step();
  rig.render(20);
  rig.service.skip();
  rig.render(10);
  rig.step();  // Notices the stop, and the waived gap lets the next message begin.
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{2});
  CHECK(rig.service.canSkip());
}

TEST(service_skip_with_nothing_current_does_nothing) {
  Rig rig;
  CHECK(!rig.service.canSkip());
  rig.service.skip();
  rig.say("first");
  rig.step();
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{1});
  CHECK(!rig.output.isStopRequested(1));  // The earlier press must not carry over.
}

TEST(service_skip_during_synthesis_cancels_before_anything_is_audible) {
  Rig rig;
  rig.engine.samplesPerChar = 100;
  rig.engine.onChunk = [&](std::size_t chunk) {
    if (chunk == 1) rig.service.skip();
  };
  rig.say("first");
  rig.step();
  CHECK(!rig.service.canSkip());
  CHECK_EQ(rig.service.stats().cancelled, std::uint64_t{1});
  rig.render(100);
  CHECK_EQ(rig.output.framesAdvanced(), std::uint64_t{0});
}

TEST(service_skip_during_synthesis_after_playback_began_stops_audio) {
  Rig rig;
  rig.engine.samplesPerChar = 100;
  rig.engine.onChunk = [&](std::size_t chunk) {
    if (chunk == 6) {
      rig.render(30);  // Past the pre-roll, so audio is already playing.
      rig.service.skip();
    }
  };
  rig.say("first");
  rig.step();
  const std::uint64_t atSkip = rig.output.framesAdvanced();
  CHECK(atSkip >= 30);
  rig.render(10);
  CHECK(rig.output.framesAdvanced() <= atSkip + 1);
  rig.step();
  CHECK(!rig.service.canSkip());
}

// Found in the headset: pressing mute during a message acted like skip, because it cancelled
// the message and unmuting never brought it back. Mute must only take the sound away.
TEST(service_mute_during_a_message_does_not_cancel_it) {
  Rig rig;
  rig.say("first");
  rig.step();
  rig.say("second");
  rig.step();
  CHECK_EQ(rig.service.queuedCount(), std::uint32_t{1});
  rig.render(20);

  rig.service.setMuted(true);
  CHECK(rig.service.isMuted());
  CHECK(!rig.output.isStopRequested(1));
  CHECK(rig.service.canSkip());
  rig.step();
  CHECK_EQ(rig.service.queuedCount(), std::uint32_t{1});

  // It keeps moving at real-time speed, as a muted TV does.
  rig.render(20);
  CHECK_EQ(rig.output.framesAdvanced(), std::uint64_t{40});

  rig.service.setMuted(false);
  rig.finishCurrent();
  CHECK_EQ(rig.output.framesAdvanced(), std::uint64_t{140});
  CHECK_EQ(rig.service.stats().spoken, std::uint64_t{1});
  CHECK_EQ(rig.service.stats().cancelled, std::uint64_t{0});

  // The queued message was not thrown away either.
  rig.advance(2100);
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{2});
}

// The same report's other half: a message arriving during a brief mute was discarded.
TEST(service_message_arriving_while_muted_is_not_discarded) {
  Rig rig;
  rig.service.setMuted(true);
  rig.say("first");
  rig.step();
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{1});
  CHECK(rig.service.canSkip());
  rig.render(20);

  // Unmuting mid-message picks up where speech has reached, with nothing skipped.
  rig.service.setMuted(false);
  CHECK(!rig.output.isStopRequested(1));
  rig.finishCurrent();
  CHECK_EQ(rig.output.framesAdvanced(), std::uint64_t{140});
  CHECK_EQ(rig.service.stats().spoken, std::uint64_t{1});
}

TEST(service_a_long_mute_leaves_no_backlog) {
  Rig rig;
  rig.service.setMuted(true);
  rig.say("first");
  rig.step();
  rig.finishCurrent();
  rig.say("second");
  rig.advance(2100);
  rig.finishCurrent();
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{2});
  CHECK_EQ(rig.service.stats().spoken, std::uint64_t{2});

  // Speech carried on at its normal pace, so there is nothing saved up to burst out.
  rig.service.setMuted(false);
  rig.advance(3000);
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{2});
  CHECK_EQ(rig.service.queuedCount(), std::uint32_t{0});
}

TEST(service_skip_and_clear_still_work_while_muted) {
  Rig rig;
  rig.service.setMuted(true);
  rig.say("first");
  rig.step();
  rig.say("second");
  rig.step();
  rig.render(20);
  rig.service.skip();
  rig.render(10);
  rig.step();
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{2});  // The next one starts, silently.
  CHECK(rig.service.isMuted());

  rig.service.clearQueue();
  rig.render(10);
  rig.step();
  CHECK(!rig.service.canSkip());
  CHECK(rig.service.isMuted());
}

TEST(service_disable_speech_stops_everything_for_good) {
  Rig rig;
  rig.say("first");
  rig.step();
  rig.say("second");
  rig.step();
  rig.service.disableSpeech();
  CHECK(rig.output.isStopRequested(1));
  rig.render(10);
  rig.step();
  CHECK(!rig.service.canSkip());
  CHECK_EQ(rig.service.queuedCount(), std::uint32_t{0});

  rig.say("later");
  rig.advance(3000);
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{1});
  CHECK(rig.service.isEngineDisabled());
}

TEST(service_unmute_does_not_override_pause_or_protection) {
  Rig rig;
  rig.service.setUserPaused(true);
  rig.service.setMuted(true);
  rig.service.setMuted(false);
  CHECK(rig.service.isUserPaused());
  rig.say("first");
  rig.advance(3000);
  CHECK(rig.engine.spoken.empty());

  rig.service.setUserPaused(false);
  rig.service.setProtective(true);
  rig.service.setMuted(true);
  rig.service.setMuted(false);
  rig.advance(100);
  CHECK(rig.engine.spoken.empty());
}

TEST(service_clear_queue_does_not_mute_future_messages) {
  Rig rig;
  rig.say("first");
  rig.step();
  rig.say("second");
  rig.step();
  rig.render(20);
  rig.service.clearQueue();
  rig.render(10);
  rig.step();
  CHECK(!rig.service.canSkip());
  CHECK_EQ(rig.service.queuedCount(), std::uint32_t{0});
  CHECK(!rig.service.isMuted());

  rig.advance(3000);
  rig.say("third");
  rig.step();
  CHECK_EQ(rig.engine.spoken.back(), "Sam says third");
}

TEST(service_deleting_current_stops_it_without_a_worker_step) {
  Rig rig;
  ChatMessage first = rig.message("first");
  const std::string id = first.messageId;
  rig.service.submit(std::move(first));
  rig.step();
  rig.render(20);

  rig.service.submitClear({Platform::Twitch, ClearKind::Message, "chan", id, FakeClock::now});
  // Network thread path: audio has to stop even if the worker is busy synthesizing.
  CHECK(rig.output.isStopRequested(1));
  const std::uint64_t frames = rig.output.framesAdvanced();
  rig.render(50);
  CHECK(rig.output.framesAdvanced() <= frames + 1);
  rig.step();
  CHECK(!rig.service.canSkip());
}

TEST(service_deleting_paused_speech_means_resume_plays_nothing) {
  Rig rig;
  ChatMessage first = rig.message("first");
  const std::string id = first.messageId;
  rig.service.submit(std::move(first));
  rig.step();
  rig.render(20);
  rig.service.setUserPaused(true);
  rig.render(5);

  rig.service.submitClear({Platform::Twitch, ClearKind::Message, "chan", id, FakeClock::now});
  rig.render(5);
  rig.step();
  CHECK(!rig.service.canSkip());
  const std::uint64_t frames = rig.output.framesAdvanced();

  rig.service.setUserPaused(false);
  rig.render(200);
  rig.step();
  CHECK_EQ(rig.output.framesAdvanced(), frames);
}

TEST(service_deleting_pending_removes_it) {
  Rig rig;
  rig.say("first");
  rig.step();
  ChatMessage second = rig.message("second");
  const std::string id = second.messageId;
  rig.service.submit(std::move(second));
  rig.step();
  CHECK_EQ(rig.service.queuedCount(), std::uint32_t{1});

  rig.service.submitClear({Platform::Twitch, ClearKind::Message, "chan", id, FakeClock::now});
  rig.step();
  CHECK_EQ(rig.service.queuedCount(), std::uint32_t{0});
  CHECK(rig.service.canSkip());  // The unrelated current message is unaffected.
  CHECK(!rig.output.isStopRequested(1));
}

TEST(service_deletion_arriving_before_its_message_silences_it) {
  Rig rig;
  ChatMessage message = rig.message("first");
  rig.service.submitClear({Platform::Twitch, ClearKind::Message, "chan", message.messageId, FakeClock::now});
  rig.step();
  rig.service.submit(std::move(message));
  rig.step();
  CHECK(rig.engine.spoken.empty());
}

TEST(service_user_and_channel_clears_stop_matching_speech) {
  {
    Rig rig;
    ChatMessage first = rig.message("first");
    const std::string author = first.authorId;
    rig.service.submit(std::move(first));
    rig.step();
    rig.service.submitClear({Platform::Twitch, ClearKind::User, "chan", "someone else", FakeClock::now});
    CHECK(!rig.output.isStopRequested(1));
    rig.service.submitClear({Platform::Twitch, ClearKind::User, "chan", author, FakeClock::now});
    CHECK(rig.output.isStopRequested(1));
  }
  {
    Rig rig;
    rig.say("first");
    rig.step();
    rig.say("second");
    rig.step();
    rig.service.submitClear({Platform::YouTube, ClearKind::Channel, "chan", "", FakeClock::now});
    CHECK(!rig.output.isStopRequested(1));  // Same channel ID string, different platform.
    rig.service.submitClear({Platform::Twitch, ClearKind::Channel, "chan", "", FakeClock::now});
    CHECK(rig.output.isStopRequested(1));
    rig.step();
    CHECK_EQ(rig.service.queuedCount(), std::uint32_t{0});
  }
}

TEST(service_rechecks_expiry_right_before_playback) {
  Rig rig;
  rig.engine.samplesPerChar = 100;
  // The clock jumps during synthesis, as if the worker were starved under load.
  rig.engine.onChunk = [&](std::size_t chunk) {
    if (chunk == 0) FakeClock::now += 16000;
  };
  rig.say("first");
  rig.step();
  CHECK(!rig.service.canSkip());
  rig.render(100);
  CHECK_EQ(rig.output.framesAdvanced(), std::uint64_t{0});
  CHECK_EQ(rig.service.stats().expiredDropped, std::uint64_t{1});
}

TEST(service_drops_messages_from_an_old_session) {
  Rig rig;
  rig.say("first");
  rig.service.setSessionGeneration(Platform::Twitch, 7);
  rig.step();
  CHECK(rig.engine.spoken.empty());
  CHECK_EQ(rig.service.stats().staleDropped, std::uint64_t{1});

  ChatMessage fresh = rig.message("fresh");
  fresh.sessionGeneration = 7;
  rig.service.submit(std::move(fresh));
  rig.step();
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{1});
}

TEST(service_channel_change_stops_audio_already_playing) {
  Rig rig;
  rig.service.setSessionGeneration(Platform::Twitch, 1);
  ChatMessage old = rig.message("held over a pause");
  old.sessionGeneration = 1;
  rig.service.submit(std::move(old));
  rig.step();
  rig.render(20);
  rig.service.setUserPaused(true);

  rig.service.setSessionGeneration(Platform::YouTube, 2);
  rig.step();
  CHECK(!rig.output.isStopRequested(1));
  rig.service.setSessionGeneration(Platform::Twitch, 2);
  rig.step();
  CHECK(rig.output.isStopRequested(1));
}

TEST(service_switched_off_drops_a_waiting_test_and_late_messages) {
  Rig rig;
  rig.service.speakTest("sample");
  rig.service.setOff(true);
  rig.step();
  rig.say("late");  // from a chat thread already past the enabled check
  rig.advance(1000);
  CHECK(rig.engine.spoken.empty());
}

TEST(service_rapid_controls_are_bounded_and_settle) {
  Rig rig;
  rig.say("first");
  rig.step();
  rig.say("second");
  rig.step();
  for (int i = 0; i < 20000; ++i) {
    rig.service.toggleUserPaused();
    rig.service.toggleMuted();
    rig.service.skip();
    rig.service.clearQueue();
  }
  // An even number of toggles returns to the starting state.
  CHECK(!rig.service.isUserPaused());
  CHECK(!rig.service.isMuted());
  rig.render(10);
  rig.step();
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{1});
  CHECK(!rig.service.canSkip());
  CHECK_EQ(rig.service.queuedCount(), std::uint32_t{0});

  rig.advance(3000);
  rig.say("later");
  rig.step();
  CHECK_EQ(rig.engine.spoken.back(), "Sam says later");
}

TEST(service_indicator_reports_only_actual_playback) {
  Rig rig;
  const auto indicator = [&] { return rig.service.pollIndicator(FakeClock::now); };
  CHECK(indicator() == Indicator::Idle);

  // Queued text does not count. Pausing first keeps the message from starting.
  rig.service.setUserPaused(true);
  rig.say("first");
  rig.step();
  CHECK(indicator() == Indicator::Paused);
  rig.service.setUserPaused(false);

  // Active synthesis does not count.
  Indicator duringSynthesis = Indicator::Speaking;
  rig.engine.onChunk = [&](std::size_t) { duringSynthesis = indicator(); };
  rig.step();
  CHECK(duringSynthesis == Indicator::Idle);
  rig.engine.onChunk = nullptr;

  // A published utterance that is not advancing yet does not count.
  CHECK(rig.service.canSkip());
  CHECK(indicator() == Indicator::Idle);

  rig.render(20);
  CHECK(indicator() == Indicator::Speaking);

  // An output stalled mid-message, such as an underrun, stops counting after a moment.
  FakeClock::now += 500;
  CHECK(indicator() == Indicator::Idle);

  rig.render(20);
  CHECK(indicator() == Indicator::Speaking);
  rig.service.setUserPaused(true);
  CHECK(indicator() == Indicator::Paused);
  rig.service.setUserPaused(false);

  rig.service.setMuted(true);
  CHECK(indicator() == Indicator::Muted);
  rig.render(10);  // Muted speech keeps advancing, but must not show as speaking.
  rig.step();
  CHECK(indicator() == Indicator::Muted);
  rig.service.setMuted(false);
  CHECK(indicator() == Indicator::Speaking);  // It really is audible again.

  // Nothing has advanced for a while, so it stops counting as speaking.
  FakeClock::now += 500;
  CHECK(indicator() == Indicator::Idle);

  rig.service.setProtective(true);
  CHECK(indicator() == Indicator::Waiting);
}

TEST(service_protective_mode_blocks_starts_but_finishes_current) {
  Rig rig;
  rig.say("first");
  rig.step();
  rig.say("second");
  rig.step();
  rig.service.setProtective(true);
  rig.finishCurrent();
  CHECK_EQ(rig.service.stats().spoken, std::uint64_t{1});
  rig.advance(3000);
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{1});

  rig.service.setProtective(false);
  rig.step();
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{2});
}

TEST(service_game_pause_follows_policy_and_preserves_user_pause) {
  {
    ServiceConfig config;
    config.pauseWithGame = true;
    Rig rig(config);
    rig.say("first");
    rig.step();
    rig.render(20);
    rig.service.setGamePaused(true);
    rig.render(1);
    const std::uint64_t held = rig.output.framesAdvanced();
    rig.render(50);
    CHECK_EQ(rig.output.framesAdvanced(), held);

    // The user pauses during the game's pause; leaving the pause menu must respect that.
    rig.service.setUserPaused(true);
    rig.service.setGamePaused(false);
    rig.render(50);
    CHECK_EQ(rig.output.framesAdvanced(), held);
    CHECK(rig.service.isUserPaused());
  }
}

// Found in the headset: pausing a song also held speech until the song resumed.
TEST(service_speech_continues_through_game_pause_by_default) {
  Rig rig;
  rig.say("first");
  rig.step();
  rig.render(20);

  rig.service.setGamePaused(true);
  CHECK_EQ(rig.output.holdBits(), std::uint32_t{0});
  rig.render(20);
  CHECK_EQ(rig.output.framesAdvanced(), std::uint64_t{40});
  CHECK(rig.service.pollIndicator(FakeClock::now) == Indicator::Speaking);

  // New messages can start while the game stays paused, too.
  rig.finishCurrent();
  rig.say("second");
  rig.advance(2100);
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{2});
  rig.finishCurrent();
  CHECK_EQ(rig.service.stats().spoken, std::uint64_t{2});

  // The panel's own pause still works during the game's pause.
  rig.say("third");
  rig.service.setUserPaused(true);
  rig.advance(2100);
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{2});
  rig.service.setGamePaused(false);
  rig.advance(100);
  CHECK(rig.service.isUserPaused());
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{2});
}

TEST(service_policy_settings_apply_on_the_next_step) {
  Rig rig;
  PolicyConfig policy;
  policy.speakName = false;
  rig.service.updatePolicy(policy);
  rig.say("first");
  rig.step();
  CHECK_EQ(rig.engine.spoken.back(), "first");
}

TEST(service_messages_wait_out_a_long_one) {
  Rig rig({}, 30000);
  rig.engine.samplesPerChar = 70;  // Speaks at the rate the policy expects.
  PolicyConfig policy;
  policy.speakName = false;
  policy.maxChars = 200;
  policy.maxUtteranceMs = utteranceCapFor(policy);
  rig.service.updatePolicy(policy);  // As when the setting is raised during a session.
  std::string longText;
  for (int i = 0; i < 100; ++i) longText += "word" + std::to_string(i) + " ";

  rig.say(longText);
  rig.step();
  CHECK(rig.engine.spoken.back().size() > 190);
  rig.say(longText);
  rig.step();
  rig.say("short");
  rig.step();
  // The short message did not push out the long one ahead of it.
  CHECK_EQ(rig.service.queuedCount(), std::uint32_t{2});

  for (int second = 0; second < 14; ++second) {
    rig.render(1000);
    rig.advance(1000);
  }
  CHECK_EQ(rig.service.stats().spoken, std::uint64_t{1});
  rig.advance(2000);  // The gap between utterances.
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{2});
  CHECK_EQ(rig.service.queuedCount(), std::uint32_t{1});

  // Lowering the setting brings back the normal age limit.
  policy.maxChars = 100;
  policy.maxUtteranceMs = utteranceCapFor(policy);
  rig.service.updatePolicy(policy);
  rig.step();
  CHECK_EQ(rig.service.queuedCount(), std::uint32_t{0});
}

TEST(service_test_speech_ignores_policy_but_uses_the_queue) {
  Rig rig;
  PolicyConfig policy;
  policy.mode = ReadingMode::PrefixOnly;  // Would reject this text as ordinary chat.
  rig.service.updatePolicy(policy);
  rig.service.speakTest("This is a test.");
  rig.step();
  CHECK_EQ(rig.engine.spoken.back(), "This is a test.");
  rig.finishCurrent();

  // Pressing it repeatedly is not limited by the per-user cooldown.
  rig.advance(2100);
  rig.service.speakTest("Another test.");
  rig.step();
  CHECK_EQ(rig.engine.spoken.back(), "Another test.");
  rig.finishCurrent();

  // It still respects a pause.
  rig.advance(2100);
  rig.service.setUserPaused(true);
  rig.service.speakTest("Held.");
  rig.advance(2100);
  CHECK_EQ(rig.engine.spoken.back(), "Another test.");
  rig.service.setUserPaused(false);
  rig.step();
  CHECK_EQ(rig.engine.spoken.back(), "Held.");
}

TEST(service_test_speech_runs_after_a_session_change) {
  Rig rig;
  rig.service.setSessionGeneration(Platform::Twitch, 5);
  rig.step();
  rig.service.speakTest("Still works.");
  rig.step();
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{1});
}

TEST(service_pause_with_game_setting_applies_during_a_pause) {
  Rig rig;
  rig.say("first");
  rig.step();
  rig.service.setGamePaused(true);
  rig.render(10);
  CHECK_EQ(rig.output.holdBits(), std::uint32_t{0});

  // Turned on from the pause menu: speech holds right away.
  rig.service.setPauseWithGame(true);
  CHECK_EQ(rig.output.holdBits(), SpeechOutput::kHoldGame);

  // Turned back off: it continues while the game is still paused.
  rig.service.setPauseWithGame(false);
  CHECK_EQ(rig.output.holdBits(), std::uint32_t{0});
  CHECK(rig.service.isGamePaused());

  // Turned on outside of a pause, it does nothing until the game pauses.
  rig.service.setGamePaused(false);
  rig.service.setPauseWithGame(true);
  CHECK_EQ(rig.output.holdBits(), std::uint32_t{0});
  rig.service.setGamePaused(true);
  CHECK_EQ(rig.output.holdBits(), SpeechOutput::kHoldGame);
  rig.service.setGamePaused(false);
  CHECK_EQ(rig.output.holdBits(), std::uint32_t{0});
}

TEST(service_between_songs_setting_applies_during_a_song) {
  Rig rig;
  rig.service.setInSong(true);
  rig.say("first");
  rig.step();
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{1});
  rig.finishCurrent();

  rig.service.setBetweenSongsOnly(true);
  CHECK(rig.service.gateBits() != 0);
  rig.say("second");
  rig.advance(3000);
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{1});

  rig.service.setBetweenSongsOnly(false);
  CHECK_EQ(rig.service.gateBits(), std::uint32_t{0});
  rig.step();
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{2});
}

TEST(service_replay_does_not_burst_after_being_skipped_forward) {
  Rig rig;
  ReplaySource::Config config;
  config.messagesPerSecond = 10.0f;
  ReplaySource replay(config, 0);
  replay.skipTo(60'000);  // As if switched off for a minute.
  replay.pump(60'000, rig.service);
  CHECK_EQ(replay.delivered(), std::uint64_t{1});
  replay.pump(60'100, rig.service);
  CHECK_EQ(replay.delivered(), std::uint64_t{2});
}

TEST(service_replay_keeps_working_after_a_session_change) {
  Rig rig;
  rig.service.setSessionGeneration(Platform::Twitch, 3);
  rig.service.setSessionGeneration(Platform::YouTube, 8);
  ReplaySource::Config config;
  config.messagesPerSecond = 1.0f;
  config.authorCount = 500;
  ReplaySource replay(config, FakeClock::now);
  for (int tick = 0; tick < 40; ++tick) {
    replay.pump(FakeClock::now, rig.service);
    rig.step();
    rig.render(1000);
    FakeClock::now += 1000;
  }
  CHECK(rig.engine.spoken.size() > 5);
  CHECK_EQ(rig.service.stats().staleDropped, std::uint64_t{0});
}

TEST(service_between_songs_only_blocks_starts_during_songs) {
  ServiceConfig config;
  config.betweenSongsOnly = true;
  Rig rig(config);
  rig.service.setInSong(true);
  rig.say("first");
  rig.advance(3000);
  CHECK(rig.engine.spoken.empty());
  rig.service.setInSong(false);
  rig.step();
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{1});
}

TEST(service_suspends_after_repeated_engine_failures) {
  Rig rig;
  rig.engine.forceFailure = true;
  for (int i = 0; i < 12; ++i) {
    rig.say("first");
    rig.advance(3000);
  }
  CHECK_EQ(rig.engine.spoken.size(), std::size_t{5});
  CHECK_EQ(rig.service.stats().engineFailures, std::uint64_t{5});
  CHECK(rig.service.isEngineDisabled());
  CHECK(rig.service.pollIndicator(FakeClock::now) == Indicator::Waiting);
}

TEST(service_failed_engine_init_never_speaks) {
  Rig rig;
  FakeEngine broken;
  broken.initResult = false;
  SpeechOutput output(100, 1);
  SpeechService service(ServiceConfig{}, broken, output, &FakeClock::read);
  CHECK(!service.initializeEngine());
  CHECK(!service.isEngineReady());
  CHECK(service.isEngineDisabled());
}

TEST(service_passes_rate_changes_to_the_engine) {
  Rig rig;
  rig.service.setRate(1.25f);
  rig.say("first");
  rig.step();
  CHECK_EQ(rig.engine.lastRate, 1.25f);
}

TEST(service_inbox_is_bounded_while_the_worker_is_busy) {
  Rig rig;
  for (int i = 0; i < 1000; ++i) rig.say("flood " + std::to_string(i));
  CHECK_EQ(rig.service.stats().inboxDropped, std::uint64_t{1000 - 32});
  rig.step();
  CHECK(rig.service.queuedCount() <= 3);
}

TEST(service_holds_every_bound_through_a_replayed_flood) {
  Rig rig;
  ReplaySource::Config replayConfig;
  replayConfig.messagesPerSecond = 100.0f;
  replayConfig.authorCount = 500;
  replayConfig.duplicateChance = 0.05f;
  replayConfig.deleteChance = 0.02f;
  ReplaySource replay(replayConfig, FakeClock::now);

  std::size_t startingSpoken = rig.engine.spoken.size();
  std::uint32_t maxQueued = 0;
  for (int tick = 0; tick < 60'000 / 10; ++tick) {
    FakeClock::now += 10;
    replay.pump(FakeClock::now, rig.service);
    rig.step();
    rig.render(10);  // 1 kHz, so ten frames per ten milliseconds.
    maxQueued = std::max(maxQueued, rig.service.queuedCount());
    CHECK(rig.output.writtenSamples() <= rig.output.capacitySamples());
  }
  CHECK_EQ(replay.delivered(), std::uint64_t{6001});  // From 0 to 60 s inclusive, every 10 ms.
  CHECK(maxQueued <= 3);
  // One utterance at a time with a two second gap bounds throughput far below input.
  const std::size_t synthesized = rig.engine.spoken.size() - startingSpoken;
  CHECK(synthesized > 5);
  CHECK(synthesized <= 30);
  const ServiceStats stats = rig.service.stats();
  CHECK(stats.overflowDropped > 0);
  CHECK(stats.policyRejected > 0);
}

// Real threads with the real clock. Mainly useful under ThreadSanitizer.
TEST(service_threaded_smoke) {
  class SlowEngine final : public ITtsEngine {
   public:
    bool initialize() override { return true; }
    int sampleRate() const noexcept override { return 16000; }
    const char* name() const noexcept override { return "slow"; }
    SynthStatus synthesize(const char*, const SynthOptions&, ISampleSink& sink) override {
      std::vector<std::int16_t> chunk(256, 500);
      for (int i = 0; i < 4; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (!sink.onSamples(chunk.data(), chunk.size())) return SynthStatus::Cancelled;
      }
      return SynthStatus::Ok;
    }
  } engine;

  SpeechOutput output(16000, 16);
  ServiceConfig config;
  config.minGapMs = 5;
  config.policy.userCooldownMs = 0;
  SpeechService service(config, engine, output, &monotonicMs);
  service.start();

  std::atomic<bool> running{true};
  std::thread audio([&] {
    std::vector<float> buffer(256);
    while (running.load(std::memory_order_relaxed)) {
      output.render(buffer.data(), buffer.size(), 1);
      std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
  });
  std::thread network([&] {
    int counter = 0;
    while (running.load(std::memory_order_relaxed)) {
      ChatMessage message;
      message.channelId = "chan";
      message.messageId = "m" + std::to_string(++counter);
      message.authorId = "a" + std::to_string(counter);
      message.displayName = "Sam";
      message.rawText = "hello there";
      message.receiptTimeMs = monotonicMs();
      service.submit(std::move(message));
      if (counter % 5 == 0) {
        service.submitClear({Platform::Twitch, ClearKind::Message, "chan",
                             "m" + std::to_string(counter - 1), monotonicMs()});
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  });

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1200);
  int tick = 0;
  // The main thread role: only the atomic control surface.
  while (std::chrono::steady_clock::now() < deadline) {
    ++tick;
    if (tick % 37 == 0) service.skip();
    if (tick % 53 == 0) service.toggleUserPaused();
    if (tick % 97 == 0) service.toggleMuted();
    if (tick % 211 == 0) service.clearQueue();
    service.pollIndicator(monotonicMs());
    service.setProtective(tick % 401 == 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  // Clear any pause or mute so the final stretch can actually speak.
  service.setUserPaused(false);
  service.setMuted(false);
  std::this_thread::sleep_for(std::chrono::milliseconds(150));

  running.store(false, std::memory_order_relaxed);
  network.join();
  audio.join();
  service.stop();

  const ServiceStats stats = service.stats();
  CHECK(stats.spoken + stats.cancelled > 0);
  CHECK(output.framesAdvanced() > 0);
}
