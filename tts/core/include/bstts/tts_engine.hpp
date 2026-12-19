#pragma once

#include <cstddef>
#include <cstdint>

namespace bstts {

// Receives PCM as the engine produces it. Returning false cancels the rest of the
// utterance, so a skip or delete does not have to wait for synthesis to finish.
class ISampleSink {
 public:
  virtual ~ISampleSink() = default;
  virtual bool onSamples(const std::int16_t* samples, std::size_t count) = 0;
};

enum class SynthStatus : std::uint8_t {
  Ok,         // All output was delivered.
  Cancelled,  // The sink stopped the utterance.
  Failed,     // The engine reported an error; no further output will arrive.
};

struct SynthOptions {
  float rate = 1.0f;  // Speaking rate. Must preserve pitch.
};

// Engines are used from one worker thread at a time and may block in synthesize().
class ITtsEngine {
 public:
  virtual ~ITtsEngine() = default;

  // Loads the voice and warms it. Call from a menu, never during a song, so that the
  // first live message does not pay for first-use initialization.
  virtual bool initialize() = 0;

  virtual int sampleRate() const noexcept = 0;
  virtual const char* name() const noexcept = 0;

  // text must be the plain ASCII produced by MessagePolicy. It is never treated as
  // markup, SSML, a file path or a URL.
  virtual SynthStatus synthesize(const char* text, const SynthOptions& options,
                                 ISampleSink& sink) = 0;
};

}  // namespace bstts
