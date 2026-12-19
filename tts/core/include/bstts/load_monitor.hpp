#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace bstts {

// Cheap overload hint from frame cadence, fed once per frame from existing timing data.
// It cannot tell which mod caused a hitch, and a game already missing frames with BSTTS
// disabled will trip it too. The only response is to stop starting new speech.
class LoadMonitor {
 public:
  static constexpr std::size_t kMaxWindowFrames = 90;

  struct Config {
    std::size_t windowFrames = kMaxWindowFrames;  // About one second at 90 Hz.
    float slowFactor = 1.5f;          // Slow means this much longer than the window's typical frame.
    float slowFraction = 0.10f;       // A window is bad if at least this share of frames is slow.
    std::uint32_t enterWindows = 3;   // Consecutive bad windows before protecting.
    std::uint32_t exitWindows = 10;   // Consecutive good windows before resuming.
  };

  LoadMonitor() noexcept : LoadMonitor(Config{}) {}
  explicit LoadMonitor(const Config& config) noexcept;

  // No allocation; a short partial sort once per window. Returns true when overloaded() just changed.
  bool onFrame(float frameMs) noexcept;
  bool overloaded() const noexcept { return overloaded_; }
  // The last full window, for the log.
  float typicalMs() const noexcept { return typicalMs_; }
  std::size_t slowFrames() const noexcept { return slowFrames_; }

 private:
  Config config_;
  std::array<float, kMaxWindowFrames> window_{};
  std::size_t frames_ = 0;
  float typicalMs_ = 0.0f;
  std::size_t slowFrames_ = 0;
  std::uint32_t badWindows_ = 0;
  std::uint32_t goodWindows_ = 0;
  bool overloaded_ = false;
};

}  // namespace bstts
