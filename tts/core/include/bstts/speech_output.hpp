#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace bstts {

// Leaves normal levels untouched and bends peaks smoothly toward full scale, never reaching
// it. Speech peaks sit far above its average level, so making it loud enough to hear over
// music would otherwise mean hard clipping, which sounds harsh and hurts intelligibility.
inline float softLimit(float value) noexcept {
  constexpr float kKnee = 0.7f;
  const float magnitude = value < 0.0f ? -value : value;
  if (magnitude <= kKnee) return value;
  const float over = (magnitude - kKnee) / (1.0f - kKnee);
  const float limited = kKnee + (1.0f - kKnee) * over / (1.0f + over);
  return value < 0.0f ? -limited : limited;
}

// Lock-free handoff of one utterance from the speech worker to the audio callback.
//
// A single preallocated buffer holds the current utterance, with no ring and no wrap.
// The producer only appends and the consumer only reads forward, so playback can start
// while synthesis is still running, and pausing holds the read position in place.
//
// Threads:
//   producer  begin / write / publish / finishWriting / release (speech worker only)
//   consumer  render (audio thread only). Never blocks, allocates or takes a lock.
//   any       requestStop, setHoldBit, setVolume and the read-only queries
class SpeechOutput {
 public:
  using UtteranceId = std::uint64_t;

  // Each bit is an independent reason to hold playback, so resuming from the game's
  // pause menu cannot clear a pause the user asked for.
  static constexpr std::uint32_t kHoldUser = 1u << 0;
  static constexpr std::uint32_t kHoldGame = 1u << 1;

  // capacitySamples bounds both memory and utterance length. The sample storage is
  // allocated here, which must happen in a menu.
  explicit SpeechOutput(std::size_t capacitySamples, std::uint32_t fadeFrames = 128);

  // --- Producer ---
  // Prepares for a new utterance. Requires ids that increase and a prior release().
  void begin(UtteranceId id, std::size_t maxSamples) noexcept;
  // Appends samples, returning how many fit. A short count means the cap was reached.
  std::size_t write(const std::int16_t* samples, std::size_t count) noexcept;
  // Makes the utterance audible. Call once its pre-playback checks have passed.
  void publish() noexcept;
  void finishWriting() noexcept;
  // Takes the utterance away from the consumer. Waits only for a render call already in
  // progress, never for a future one, so this cannot hang if audio has stopped running.
  void release() noexcept;
  std::size_t writtenSamples() const noexcept { return written_.load(std::memory_order_relaxed); }

  // --- Consumer ---
  // Fills interleaved float output. Unused output is always written as silence.
  void render(float* out, std::size_t frames, int channels) noexcept;

  // --- Any thread ---
  // Stops this utterance and every earlier one. Takes effect on the next render.
  void requestStop(UtteranceId id) noexcept;
  bool isStopRequested(UtteranceId id) const noexcept {
    return id <= stopFloor_.load(std::memory_order_acquire);
  }
  // Changes whenever a stop is requested. Unity's audio path delivers chunks of up to 256 ms
  // ahead of playback, so the game side watches this to flush audio already handed over.
  UtteranceId stopFloor() const noexcept { return stopFloor_.load(std::memory_order_relaxed); }
  // True once the consumer has finished this utterance, or faded it out after a stop.
  bool isDone(UtteranceId id) const noexcept {
    return doneId_.load(std::memory_order_acquire) == id;
  }

  void setHoldBit(std::uint32_t bit, bool on) noexcept;
  std::uint32_t holdBits() const noexcept { return hold_.load(std::memory_order_relaxed); }

  void setVolume(float volume) noexcept { volume_.store(volume, std::memory_order_relaxed); }
  float volume() const noexcept { return volume_.load(std::memory_order_relaxed); }

  // Frames that actually carried speech. Silence, holds and underruns do not count, which
  // is what makes the speaking indicator truthful.
  std::uint64_t framesAdvanced() const noexcept {
    return framesAdvanced_.load(std::memory_order_relaxed);
  }
  std::uint64_t underrunFrames() const noexcept {
    return underrunFrames_.load(std::memory_order_relaxed);
  }
  std::uint64_t renderCalls() const noexcept { return renderCalls_.load(std::memory_order_relaxed); }
  std::uint64_t framesRequested() const noexcept {
    return framesRequested_.load(std::memory_order_relaxed);
  }
  std::uint32_t maxRenderFrames() const noexcept {
    return maxRenderFrames_.load(std::memory_order_relaxed);
  }
  std::size_t capacitySamples() const noexcept { return capacity_; }

 private:
  const std::size_t capacity_;
  const std::unique_ptr<std::int16_t[]> samples_;
  const float fadeStep_;

  // Producer-owned.
  UtteranceId pendingId_ = 0;
  std::size_t limit_ = 0;

  // Producer to consumer.
  std::atomic<UtteranceId> activeId_{0};
  std::atomic<std::size_t> written_{0};
  std::atomic<bool> writeFinished_{false};

  // Pairs with activeId_ so release() knows the consumer has let go of the buffer.
  std::atomic<bool> inRender_{false};

  // Shared controls.
  std::atomic<UtteranceId> stopFloor_{0};
  std::atomic<std::uint32_t> hold_{0};
  std::atomic<float> volume_{1.0f};

  // Consumer to everyone.
  std::atomic<UtteranceId> doneId_{0};
  std::atomic<std::uint64_t> framesAdvanced_{0};
  std::atomic<std::uint64_t> underrunFrames_{0};
  std::atomic<std::uint64_t> renderCalls_{0};
  std::atomic<std::uint64_t> framesRequested_{0};
  std::atomic<std::uint32_t> maxRenderFrames_{0};

  // Consumer-owned.
  UtteranceId renderId_ = 0;
  std::size_t readPos_ = 0;
  float gain_ = 0.0f;
};

}  // namespace bstts
