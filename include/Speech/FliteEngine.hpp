#pragma once

#include <array>
#include <atomic>
#include <cstddef>

#include "bstts/tts_engine.hpp"

struct cst_voice_struct;
struct cst_audio_streaming_info_struct;

namespace bstts {

// Flite with a choice of compiled-in voices. A voice is registered and warmed the first time
// it is used, then kept, so switching back is free. Switching happens on the worker, just
// before the next utterance, so the caller never waits for it.
class FliteEngine final : public ITtsEngine {
 public:
  using RegisterVoiceFn = cst_voice_struct* (*)(const char* voxdir);
  struct Voice {
    const char* name;
    RegisterVoiceFn registerVoice;  // a Flite voice entry point, such as register_cmu_us_kal16
  };
  static constexpr std::size_t kMaxVoices = 4;

  // `voices` must outlive the engine.
  FliteEngine(const Voice* voices, std::size_t count, std::size_t initial) noexcept;

  // Any thread. Takes effect before the next utterance.
  void selectVoice(std::size_t index) noexcept;

  bool initialize() override;
  int sampleRate() const noexcept override { return sampleRate_; }
  const char* name() const noexcept override { return voices_[current_].name; }
  SynthStatus synthesize(const char* text, const SynthOptions& options,
                         ISampleSink& sink) override;

  // Count of engine errors that were caught instead of terminating the process.
  std::uint32_t caughtErrors() const noexcept { return caughtErrors_; }

 private:
  struct Loaded {
    cst_voice_struct* voice = nullptr;
    cst_audio_streaming_info_struct* streamInfo = nullptr;
    float appliedRate = 0.0f;
  };
  bool load(std::size_t index);

  const Voice* voices_;
  std::size_t count_;
  std::atomic<std::size_t> requested_;
  std::size_t current_;  // worker
  std::array<Loaded, kMaxVoices> loaded_{};
  int sampleRate_ = 0;
  std::uint32_t caughtErrors_ = 0;
};

}  // namespace bstts
