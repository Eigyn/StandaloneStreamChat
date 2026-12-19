#include "bstts/speech_output.hpp"

#include <algorithm>
#include <cstring>
#include <thread>

namespace bstts {
namespace {

void writeSilence(float* out, std::size_t samples) noexcept {
  if (samples > 0) std::memset(out, 0, samples * sizeof(float));
}

}  // namespace

SpeechOutput::SpeechOutput(std::size_t capacitySamples, std::uint32_t fadeFrames)
    : capacity_(capacitySamples),
      samples_(new std::int16_t[capacitySamples]()),
      fadeStep_(1.0f / static_cast<float>(std::max<std::uint32_t>(fadeFrames, 1))) {}

void SpeechOutput::begin(UtteranceId id, std::size_t maxSamples) noexcept {
  pendingId_ = id;
  limit_ = std::min(maxSamples, capacity_);
  written_.store(0, std::memory_order_relaxed);
  writeFinished_.store(false, std::memory_order_relaxed);
}

std::size_t SpeechOutput::write(const std::int16_t* samples, std::size_t count) noexcept {
  const std::size_t at = written_.load(std::memory_order_relaxed);
  const std::size_t accepted = std::min(count, limit_ - at);
  if (accepted > 0) {
    std::memcpy(samples_.get() + at, samples, accepted * sizeof(std::int16_t));
    written_.store(at + accepted, std::memory_order_release);
  }
  return accepted;
}

void SpeechOutput::publish() noexcept {
  // Sequentially consistent, as is every access to activeId_ and inRender_: release()
  // and render() form a Dekker pair that needs a single total order to be correct.
  activeId_.store(pendingId_, std::memory_order_seq_cst);
}

void SpeechOutput::finishWriting() noexcept {
  writeFinished_.store(true, std::memory_order_release);
}

void SpeechOutput::release() noexcept {
  activeId_.store(0, std::memory_order_seq_cst);
  // A render call is a short copy. This is bounded by one call on a background thread,
  // and cannot deadlock: a render that starts after the store sees no active utterance.
  while (inRender_.load(std::memory_order_seq_cst)) std::this_thread::yield();
  pendingId_ = 0;
}

void SpeechOutput::requestStop(UtteranceId id) noexcept {
  UtteranceId current = stopFloor_.load(std::memory_order_relaxed);
  while (current < id &&
         !stopFloor_.compare_exchange_weak(current, id, std::memory_order_release,
                                           std::memory_order_relaxed)) {
  }
}

void SpeechOutput::setHoldBit(std::uint32_t bit, bool on) noexcept {
  if (on) {
    hold_.fetch_or(bit, std::memory_order_relaxed);
  } else {
    hold_.fetch_and(~bit, std::memory_order_relaxed);
  }
}

void SpeechOutput::render(float* out, std::size_t frames, int channels) noexcept {
  const std::size_t channelCount = static_cast<std::size_t>(std::max(channels, 1));

  inRender_.store(true, std::memory_order_seq_cst);
  const UtteranceId id = activeId_.load(std::memory_order_seq_cst);

  renderCalls_.fetch_add(1, std::memory_order_relaxed);
  framesRequested_.fetch_add(frames, std::memory_order_relaxed);
  if (frames > maxRenderFrames_.load(std::memory_order_relaxed)) {
    maxRenderFrames_.store(static_cast<std::uint32_t>(frames), std::memory_order_relaxed);
  }

  std::size_t frame = 0;
  std::uint64_t advanced = 0;
  std::uint64_t underrun = 0;

  if (id != 0 && doneId_.load(std::memory_order_relaxed) != id) {
    if (id != renderId_) {
      renderId_ = id;
      readPos_ = 0;
      gain_ = 0.0f;
    }

    const bool stopping = id <= stopFloor_.load(std::memory_order_acquire);
    const bool holding = hold_.load(std::memory_order_relaxed) != 0;
    const float volume = volume_.load(std::memory_order_relaxed);
    const float target = (stopping || holding) ? 0.0f : volume;
    // Scaled so that a fade takes the same time at any volume above unity.
    const float step = fadeStep_ * std::max(volume, 1.0f);
    const std::size_t available = written_.load(std::memory_order_acquire);
    const bool finished = writeFinished_.load(std::memory_order_acquire);
    const std::int16_t* const samples = samples_.get();
    bool done = false;

    for (; frame < frames; ++frame) {
      // Short ramps keep start, stop and pause free of clicks.
      if (gain_ < target) {
        gain_ = std::min(gain_ + step, target);
      } else if (gain_ > target) {
        gain_ = std::max(gain_ - step, target);
      }

      if (stopping && gain_ <= 0.0f) {
        done = true;
        break;
      }
      if (holding && gain_ <= 0.0f) break;  // Position is kept; the rest is silence.

      if (readPos_ >= available) {
        if (finished) {
          done = true;
          break;
        }
        // Synthesis fell behind. Output silence rather than ever waiting for it.
        underrun = frames - frame;
        break;
      }

      const float value = softLimit(static_cast<float>(samples[readPos_++]) * gain_ / 32768.0f);
      for (std::size_t channel = 0; channel < channelCount; ++channel) {
        out[frame * channelCount + channel] = value;
      }
      ++advanced;
    }

    if (done) doneId_.store(id, std::memory_order_release);
  }

  writeSilence(out + frame * channelCount, (frames - frame) * channelCount);

  if (advanced > 0) framesAdvanced_.fetch_add(advanced, std::memory_order_relaxed);
  if (underrun > 0) underrunFrames_.fetch_add(underrun, std::memory_order_relaxed);

  inRender_.store(false, std::memory_order_seq_cst);
}

}  // namespace bstts
