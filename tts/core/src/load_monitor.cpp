#include "bstts/load_monitor.hpp"

#include <algorithm>

namespace bstts {

LoadMonitor::LoadMonitor(const Config& config) noexcept : config_(config) {
  config_.windowFrames = std::clamp<std::size_t>(config_.windowFrames, 1, kMaxWindowFrames);
}

bool LoadMonitor::onFrame(float frameMs) noexcept {
  if (frameMs <= 0.0f) return false;  // Paused time scale or a first frame.

  window_[frames_] = frameMs;
  if (++frames_ < config_.windowFrames) return false;

  // The typical frame is the lower quartile, which adapts to any refresh rate without querying
  // the display. The fastest frame would not do: one early frame made every normal frame after
  // it look slow. The median would hide a game that misses more than half its frames.
  const auto end = window_.begin() + static_cast<std::ptrdiff_t>(frames_);
  const auto typical = window_.begin() + static_cast<std::ptrdiff_t>(frames_ / 4);
  std::nth_element(window_.begin(), typical, end);
  typicalMs_ = *typical;
  slowFrames_ = static_cast<std::size_t>(std::count_if(
      typical, end, [limit = typicalMs_ * config_.slowFactor](float ms) { return ms > limit; }));
  const bool bad = static_cast<float>(slowFrames_) >= config_.slowFraction * static_cast<float>(frames_);
  frames_ = 0;

  if (bad) {
    goodWindows_ = 0;
    if (!overloaded_ && ++badWindows_ >= config_.enterWindows) {
      overloaded_ = true;
      badWindows_ = 0;
      return true;
    }
  } else {
    badWindows_ = 0;
    if (overloaded_ && ++goodWindows_ >= config_.exitWindows) {
      overloaded_ = false;
      goodWindows_ = 0;
      return true;
    }
  }
  return false;
}

}  // namespace bstts
