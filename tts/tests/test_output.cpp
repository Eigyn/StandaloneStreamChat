#include <atomic>
#include <cmath>
#include <cstdint>
#include <latch>
#include <thread>
#include <vector>

#include "bstts/speech_output.hpp"
#include "test_harness.hpp"

using namespace bstts;

namespace {

// A one-frame fade means samples pass through unscaled, so values can be compared exactly.
constexpr std::uint32_t kNoFade = 1;

float expected(std::int16_t sample) { return static_cast<float>(sample) / 32768.0f; }

std::vector<std::int16_t> ramp(std::size_t count, std::int16_t first = 1) {
  std::vector<std::int16_t> out(count);
  for (std::size_t i = 0; i < count; ++i) out[i] = static_cast<std::int16_t>(first + i);
  return out;
}

void startUtterance(SpeechOutput& output, std::uint64_t id, const std::vector<std::int16_t>& samples,
                    bool finish = true) {
  output.begin(id, output.capacitySamples());
  output.write(samples.data(), samples.size());
  output.publish();
  if (finish) output.finishWriting();
}

}  // namespace

TEST(output_is_silent_with_nothing_published) {
  SpeechOutput output(100, kNoFade);
  std::vector<float> buffer(16, 0.5f);
  output.render(buffer.data(), 16, 1);
  for (const float value : buffer) CHECK_EQ(value, 0.0f);

  // Written but not published must stay inaudible until its final checks pass.
  const auto samples = ramp(8);
  output.begin(1, 100);
  output.write(samples.data(), samples.size());
  std::fill(buffer.begin(), buffer.end(), 0.5f);
  output.render(buffer.data(), 16, 1);
  for (const float value : buffer) CHECK_EQ(value, 0.0f);
  CHECK_EQ(output.framesAdvanced(), std::uint64_t{0});
}

TEST(output_plays_samples_in_order_then_finishes) {
  SpeechOutput output(100, kNoFade);
  const auto samples = ramp(6);
  startUtterance(output, 1, samples);

  std::vector<float> buffer(4);
  output.render(buffer.data(), 4, 1);
  for (std::size_t i = 0; i < 4; ++i) CHECK_EQ(buffer[i], expected(samples[i]));
  CHECK(!output.isDone(1));

  output.render(buffer.data(), 4, 1);
  CHECK_EQ(buffer[0], expected(samples[4]));
  CHECK_EQ(buffer[1], expected(samples[5]));
  CHECK_EQ(buffer[2], 0.0f);
  CHECK_EQ(buffer[3], 0.0f);
  CHECK(output.isDone(1));
  CHECK_EQ(output.framesAdvanced(), std::uint64_t{6});
}

TEST(output_duplicates_mono_to_each_channel) {
  SpeechOutput output(100, kNoFade);
  const auto samples = ramp(2, 100);
  startUtterance(output, 1, samples);
  std::vector<float> buffer(6, 0.5f);
  output.render(buffer.data(), 3, 2);
  CHECK_EQ(buffer[0], expected(100));
  CHECK_EQ(buffer[1], expected(100));
  CHECK_EQ(buffer[2], expected(101));
  CHECK_EQ(buffer[3], expected(101));
  CHECK_EQ(buffer[4], 0.0f);
  CHECK_EQ(buffer[5], 0.0f);
  CHECK_EQ(output.framesAdvanced(), std::uint64_t{2});
}

TEST(output_hold_keeps_position_until_every_reason_clears) {
  SpeechOutput output(100, kNoFade);
  const auto samples = ramp(10);
  startUtterance(output, 1, samples);
  std::vector<float> buffer(3);

  output.render(buffer.data(), 3, 1);
  CHECK_EQ(output.framesAdvanced(), std::uint64_t{3});

  output.setHoldBit(SpeechOutput::kHoldUser, true);
  output.setHoldBit(SpeechOutput::kHoldGame, true);
  // The one-frame fade consumes a single sample on the way to silence, then holds.
  output.render(buffer.data(), 3, 1);
  const std::uint64_t heldAt = output.framesAdvanced();
  output.render(buffer.data(), 3, 1);
  for (const float value : buffer) CHECK_EQ(value, 0.0f);
  CHECK_EQ(output.framesAdvanced(), heldAt);
  CHECK(!output.isDone(1));

  // Resuming the game must not clear a pause the user asked for.
  output.setHoldBit(SpeechOutput::kHoldGame, false);
  output.render(buffer.data(), 3, 1);
  CHECK_EQ(output.framesAdvanced(), heldAt);

  output.setHoldBit(SpeechOutput::kHoldUser, false);
  while (!output.isDone(1)) output.render(buffer.data(), 3, 1);
  CHECK_EQ(output.framesAdvanced(), std::uint64_t{10});
}

TEST(output_stop_is_immediate_and_works_while_held) {
  SpeechOutput output(100, kNoFade);
  const auto samples = ramp(50);
  startUtterance(output, 1, samples);
  std::vector<float> buffer(5);
  output.render(buffer.data(), 5, 1);

  output.requestStop(1);
  CHECK(output.isStopRequested(1));
  output.render(buffer.data(), 5, 1);
  CHECK(output.isDone(1));
  const std::uint64_t stoppedAt = output.framesAdvanced();
  output.render(buffer.data(), 5, 1);
  CHECK_EQ(output.framesAdvanced(), stoppedAt);

  output.release();
  startUtterance(output, 2, samples);
  output.render(buffer.data(), 5, 1);
  output.setHoldBit(SpeechOutput::kHoldUser, true);
  output.render(buffer.data(), 5, 1);
  output.requestStop(2);
  output.render(buffer.data(), 5, 1);
  CHECK(output.isDone(2));
}

TEST(output_stop_floor_covers_earlier_ids_only) {
  SpeechOutput output(100, kNoFade);
  output.requestStop(5);
  CHECK(output.isStopRequested(4));
  CHECK(output.isStopRequested(5));
  CHECK(!output.isStopRequested(6));
  output.requestStop(3);  // Must not lower the floor.
  CHECK(output.isStopRequested(5));
}

TEST(output_fades_instead_of_clicking) {
  SpeechOutput output(1000, 4);
  const std::vector<std::int16_t> samples(100, 16384);
  startUtterance(output, 1, samples);

  std::vector<float> buffer(4);
  output.render(buffer.data(), 4, 1);
  CHECK(std::fabs(buffer[0] - 0.125f) < 1e-5f);  // Quarter gain on half-scale input.
  CHECK(std::fabs(buffer[3] - 0.5f) < 1e-5f);

  output.requestStop(1);
  output.render(buffer.data(), 4, 1);
  CHECK(buffer[0] < 0.5f);
  CHECK(buffer[1] < buffer[0]);
  CHECK(output.isDone(1));
}

TEST(output_volume_above_unity_is_limited_without_hard_clipping) {
  SpeechOutput output(100, kNoFade);
  const std::vector<std::int16_t> samples = {4096, 16384, 32767, -32768};
  startUtterance(output, 1, samples);
  output.setVolume(3.0f);  // Make-up gain for quiet voices may exceed unity.
  std::vector<float> buffer(4);
  output.render(buffer.data(), 4, 1);
  CHECK_EQ(buffer[0], 0.375f);    // Below the knee, so plain gain.
  CHECK(buffer[1] > 0.7f);        // Above the knee, so compressed.
  CHECK(buffer[1] < 1.0f);
  CHECK(buffer[2] > buffer[1]);   // Louder input still comes out louder.
  CHECK(buffer[2] < 1.0f);
  CHECK(buffer[3] < -0.7f);
  CHECK(buffer[3] > -1.0f);
}

TEST(output_soft_limit_is_identity_below_the_knee_then_smooth_and_bounded) {
  CHECK_EQ(softLimit(0.0f), 0.0f);
  CHECK_EQ(softLimit(0.5f), 0.5f);
  CHECK_EQ(softLimit(-0.5f), -0.5f);
  CHECK_EQ(softLimit(0.7f), 0.7f);

  float previous = 0.0f;
  for (float x = 0.0f; x < 20.0f; x += 0.001f) {
    const float y = softLimit(x);
    CHECK(y >= previous);                  // Monotonic: no distortion from reversal.
    CHECK(y < 1.0f);                       // Never reaches full scale.
    CHECK(y - previous <= 0.001f + 1e-5f); // Slope never above one, so no kink at the knee.
    CHECK_EQ(softLimit(-x), -y);           // Symmetric.
    previous = y;
  }
}

TEST(output_fade_time_does_not_depend_on_volume) {
  SpeechOutput output(1000, 4);
  const std::vector<std::int16_t> samples(100, 1000);
  startUtterance(output, 1, samples);
  output.setVolume(8.0f);
  std::vector<float> buffer(4);
  output.render(buffer.data(), 4, 1);
  // Full volume by the fourth frame of a four-frame fade.
  CHECK(std::fabs(buffer[3] - 1000.0f * 8.0f / 32768.0f) < 1e-5f);
  CHECK(buffer[0] < buffer[3]);
}

TEST(output_counts_requested_frames_even_when_silent) {
  SpeechOutput output(100, kNoFade);
  std::vector<float> buffer(16);
  output.render(buffer.data(), 16, 1);
  output.render(buffer.data(), 16, 1);
  CHECK_EQ(output.framesRequested(), std::uint64_t{32});
  CHECK_EQ(output.framesAdvanced(), std::uint64_t{0});
}

TEST(output_underrun_gives_silence_and_recovers) {
  SpeechOutput output(100, kNoFade);
  const auto first = ramp(2);
  startUtterance(output, 1, first, /*finish=*/false);
  std::vector<float> buffer(5, 0.5f);
  output.render(buffer.data(), 5, 1);
  CHECK_EQ(buffer[1], expected(first[1]));
  CHECK_EQ(buffer[2], 0.0f);
  CHECK_EQ(output.underrunFrames(), std::uint64_t{3});
  CHECK(!output.isDone(1));

  // Silence from an underrun must not count as speech.
  CHECK_EQ(output.framesAdvanced(), std::uint64_t{2});

  const auto second = ramp(2, 50);
  output.write(second.data(), second.size());
  output.finishWriting();
  output.render(buffer.data(), 5, 1);
  CHECK_EQ(buffer[0], expected(50));
  CHECK_EQ(buffer[1], expected(51));
  CHECK(output.isDone(1));
}

TEST(output_enforces_the_sample_cap) {
  SpeechOutput output(10, kNoFade);
  const auto samples = ramp(20);
  output.begin(1, 8);  // Lower than capacity.
  CHECK_EQ(output.write(samples.data(), 5), std::size_t{5});
  CHECK_EQ(output.write(samples.data(), 5), std::size_t{3});
  CHECK_EQ(output.write(samples.data(), 5), std::size_t{0});
  output.release();

  output.begin(2, 1000);  // Higher than capacity.
  CHECK_EQ(output.write(samples.data(), 20), std::size_t{10});
}

TEST(output_release_does_not_wait_for_audio_to_run) {
  SpeechOutput output(100, kNoFade);
  const auto samples = ramp(50);
  startUtterance(output, 1, samples);
  output.requestStop(1);
  // No render ever runs, as during an application suspend. This must simply return.
  output.release();

  startUtterance(output, 2, samples);
  std::vector<float> buffer(1);
  output.render(buffer.data(), 1, 1);
  CHECK_EQ(buffer[0], expected(samples[0]));  // The new utterance starts from its beginning.
}

// Real threads, intended to be run under ThreadSanitizer as well. Every sample's value
// encodes its position, so the consumer can detect reordering or stale data directly.
TEST(output_concurrent_handoff_preserves_order) {
  constexpr std::size_t kCapacity = 4096;
  constexpr std::uint64_t kUtterances = 1500;
  SpeechOutput output(kCapacity, kNoFade);

  std::atomic<bool> running{true};
  std::atomic<std::uint64_t> outOfOrder{0};
  std::atomic<std::uint64_t> stopsSent{0};
  std::atomic<std::uint64_t> latestId{0};

  // Hand off one utterance before the stop and reclaim loop can run ahead of the consumer.
  const auto samples = ramp(1024);
  startUtterance(output, 1, samples);
  std::latch firstRender{1};
  float firstSample = 0.0f;
  std::thread consumer([&] {
    output.render(&firstSample, 1, 1);
    firstRender.count_down();
    std::vector<float> buffer(64);
    while (running.load(std::memory_order_relaxed)) {
      output.render(buffer.data(), buffer.size(), 1);
      float previous = 0.0f;
      for (const float value : buffer) {
        // Within a render call a nonzero run must count up by exactly one sample step.
        if (value != 0.0f && previous != 0.0f &&
            std::fabs(value - previous - 1.0f / 32768.0f) > 1e-6f) {
          outOfOrder.fetch_add(1, std::memory_order_relaxed);
        }
        previous = value;
      }
    }
  });

  firstRender.wait();
  output.release();
  std::thread controller([&] {
    std::uint32_t tick = 0;
    while (running.load(std::memory_order_relaxed)) {
      const std::uint64_t id = latestId.load(std::memory_order_relaxed);
      if (id != 0 && ++tick % 7 == 0) {
        output.requestStop(id);
        stopsSent.fetch_add(1, std::memory_order_relaxed);
      }
      output.setHoldBit(SpeechOutput::kHoldUser, tick % 11 == 0);
      std::this_thread::yield();
    }
  });

  for (std::uint64_t id = 2; id <= kUtterances; ++id) {
    output.begin(id, kCapacity);
    latestId.store(id, std::memory_order_relaxed);
    output.write(samples.data(), 256);
    output.publish();
    output.write(samples.data() + 256, 256);
    output.finishWriting();
    // Give the consumer a moment, then reclaim whether or not it has finished.
    if (id % 3 == 0) std::this_thread::yield();
    output.release();
  }

  running.store(false, std::memory_order_relaxed);
  consumer.join();
  controller.join();
  CHECK_EQ(firstSample, expected(samples[0]));
  CHECK_EQ(outOfOrder.load(), std::uint64_t{0});
}
