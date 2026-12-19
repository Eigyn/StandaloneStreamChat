#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>

#include "bstts/chat_message.hpp"
#include "bstts/message_policy.hpp"
#include "bstts/speech_output.hpp"
#include "bstts/speech_queue.hpp"
#include "bstts/tts_engine.hpp"

namespace bstts {

// What the floating panel shows. Speaking means audio is really advancing: queued text,
// active synthesis or an idle audio source never count.
enum class Indicator : std::uint8_t { Idle, Speaking, Paused, Muted, Waiting };

struct ServiceConfig {
  PolicyConfig policy;
  QueueLimits queue;
  TimeMs minGapMs = 2000;           // Between utterances. A user skip waives it.
  TimeMs preRollMs = 120;           // Buffered before playback begins, to avoid underruns.
  std::size_t maxInbox = 32;        // Messages waiting for policy. Oldest dropped when full.
  std::size_t maxControlInbox = 128;
  bool pauseWithGame = false;       // Off means speech carries on through the game's pause menu.
  bool betweenSongsOnly = false;
  std::uint32_t maxEngineFailures = 5;  // Then speech suspends rather than retrying forever.
};

struct ServiceStats {
  std::uint64_t spoken = 0;
  std::uint64_t cancelled = 0;
  std::uint64_t inboxDropped = 0;
  std::uint64_t flushedDropped = 0;
  std::uint64_t staleDropped = 0;
  std::uint64_t overflowDropped = 0;
  std::uint64_t expiredDropped = 0;
  std::uint64_t engineFailures = 0;
  std::uint64_t policyRejected = 0;
  float lastSynthMs = 0.0f;
  float maxSynthMs = 0.0f;
  float lastFirstChunkMs = 0.0f;
  float maxFirstChunkMs = 0.0f;
};

// Connects policy, queue, engine and audio output.
//
// Threads:
//   network threads  submit, submitClear, setSessionGeneration. Short mutex sections only.
//   main thread      the control methods. Atomics only: they never block on the worker,
//                    which runs at low priority and could otherwise stall a frame.
//   worker           step(), usually via start(). Tests call step() directly with a fake clock.
class SpeechService {
 public:
  using ClockFn = TimeMs (*)();
  using TickHook = std::function<void(TimeMs)>;

  SpeechService(ServiceConfig config, ITtsEngine& engine, SpeechOutput& output, ClockFn clock);
  ~SpeechService();

  SpeechService(const SpeechService&) = delete;
  SpeechService& operator=(const SpeechService&) = delete;

  // Starts the low-priority worker, which initializes the engine first.
  void start();
  void stop();

  // Network threads.
  void submit(ChatMessage message);
  void submitClear(ChatClearEvent event);
  void setSessionGeneration(Platform platform, std::uint32_t generation) noexcept;
  std::uint32_t sessionGeneration(Platform platform) const noexcept {
    return sessionGeneration_[static_cast<std::size_t>(platform)].load(std::memory_order_relaxed);
  }

  // Settings changes. These take the same short lock as the network threads, so unlike the
  // controls below they are for menus and the pause menu, not for use during active play.
  void updatePolicy(PolicyConfig policy);
  // Speaks text as it stands, ignoring the policy, but still waits its turn in the queue.
  void speakTest(std::string text);

  // Main thread controls. All are safe to call repeatedly and rapidly.
  void setUserPaused(bool paused) noexcept;
  void toggleUserPaused() noexcept { setUserPaused(!isUserPaused()); }
  // Like muting a TV: only the sound goes away. Speech keeps advancing in real time and
  // nothing is cancelled, so unmuting picks up wherever speech has reached by then, and no
  // backlog can build up. This class only records the flag, because the audio bridge can
  // silence audio already handed to the engine, which render() could not.
  void setMuted(bool muted) noexcept { muted_.store(muted, std::memory_order_relaxed); }
  void toggleMuted() noexcept { setMuted(!isMuted()); }
  void skip() noexcept;
  void clearQueue() noexcept;
  // Speech switched off: drops what is waiting or being said, and starts nothing, including
  // anything a chat thread was still submitting, until switched back on.
  void setOff(bool off) noexcept;
  // Stops all speech for the rest of the session, after a failure in the game side.
  void disableSpeech() noexcept;
  void setGamePaused(bool paused) noexcept;
  void setInSong(bool inSong) noexcept;
  void setProtective(bool protective) noexcept;
  // Take effect right away, including if the game is already paused or in a song.
  void setPauseWithGame(bool pauseWithGame) noexcept;
  void setBetweenSongsOnly(bool betweenSongsOnly) noexcept;
  void setVolume(float volume) noexcept { output_.setVolume(volume); }
  void setRate(float rate) noexcept { rate_.store(rate, std::memory_order_relaxed); }
  // Abandons speech when the application is suspended.
  void onApplicationSuspended() noexcept { clearQueue(); }

  bool isUserPaused() const noexcept;
  bool isMuted() const noexcept { return muted_.load(std::memory_order_relaxed); }
  bool isInSong() const noexcept { return inSong_.load(std::memory_order_relaxed); }
  bool isGamePaused() const noexcept { return gamePaused_.load(std::memory_order_relaxed); }
  bool canSkip() const noexcept { return currentId_.load(std::memory_order_relaxed) != 0; }
  bool isEngineReady() const noexcept { return engineReady_.load(std::memory_order_acquire); }
  bool isEngineDisabled() const noexcept;
  std::uint32_t queuedCount() const noexcept { return queued_.load(std::memory_order_relaxed); }
  // For diagnostics. Reasons not to start new speech: 2 protective, 4 song-blocked,
  // 8 engine disabled, 16 switched off.
  std::uint32_t gateBits() const noexcept { return gates_.load(std::memory_order_relaxed); }

  // Call from one thread at a low rate. It compares playback counters between calls.
  Indicator pollIndicator(TimeMs now) noexcept;

  ServiceStats stats() const noexcept;

  // Runs on the worker once per step. Used for periodic stats logging.
  void setTickHook(TickHook hook) { tickHook_ = std::move(hook); }

  // --- Worker ---
  bool initializeEngine();
  // Does one bounded round of work and returns how long the worker may sleep. May run
  // synthesis inline, so it can take as long as one utterance takes to generate.
  TimeMs step(TimeMs now);

 private:
  class EngineSink;

  static constexpr std::uint32_t kGateProtective = 1u << 1;
  static constexpr std::uint32_t kGateSongBlocked = 1u << 2;
  static constexpr std::uint32_t kGateEngineDisabled = 1u << 3;
  static constexpr std::uint32_t kGateOff = 1u << 4;

  static constexpr std::uint32_t kCmdFlush = 1u << 0;
  static constexpr std::uint32_t kCmdSkip = 1u << 1;

  void threadMain();
  void wake() noexcept;
  void setGate(std::uint32_t bit, bool on) noexcept;

  void drainControl(TimeMs now);
  void drainInbox(TimeMs now);
  void serviceCurrent(TimeMs now);
  void speak(SpeechItem item, TimeMs now);
  void endCurrent(bool cancelled, TimeMs now);
  bool preflight(const SpeechItem& item, TimeMs now);
  bool canStartNew(TimeMs now) const noexcept;
  void stopCurrentIfMatches(const ChatClearEvent& event) noexcept;

  ServiceConfig config_;
  ITtsEngine& engine_;
  SpeechOutput& output_;
  ClockFn clock_;
  TickHook tickHook_;

  // Shared by network threads and the worker.
  std::mutex mutex_;
  std::condition_variable wakeup_;
  std::deque<ChatMessage> inbox_;
  std::deque<ChatClearEvent> controlInbox_;
  std::optional<PolicyConfig> pendingPolicy_;
  std::optional<std::string> pendingTest_;
  bool stopRequested_ = false;

  std::atomic<bool> wakeRequested_{false};
  std::atomic<std::uint32_t> gates_{0};
  std::atomic<std::uint32_t> commands_{0};
  std::atomic<bool> muted_{false};
  std::atomic<bool> gamePaused_{false};
  std::atomic<bool> inSong_{false};
  std::atomic<bool> pauseWithGame_{false};
  std::atomic<bool> betweenSongsOnly_{false};
  std::atomic<float> rate_{1.0f};
  std::atomic<bool> engineReady_{false};
  std::array<std::atomic<std::uint32_t>, kPlatformCount> sessionGeneration_{};
  std::array<std::uint32_t, kPlatformCount> appliedGeneration_{};

  // Published by the worker so other threads can act on the current utterance directly.
  std::atomic<std::uint64_t> currentId_{0};
  std::atomic<std::uint64_t> currentMessageKey_{0};
  std::atomic<std::uint64_t> currentChannelKey_{0};
  std::atomic<std::uint64_t> currentAuthorKey_{0};
  std::atomic<std::uint32_t> queued_{0};

  // Worker-owned.
  MessagePolicy policy_;
  SpeechQueue queue_;
  std::uint64_t nextId_ = 0;
  Platform currentPlatform_{};
  bool published_ = false;
  bool skipWaivesGap_ = false;
  TimeMs lastEndMs_ = INT64_MIN / 2;
  TimeMs stopSeenAtMs_ = -1;
  std::uint32_t consecutiveFailures_ = 0;

  // Written by the worker, read by anyone through stats().
  std::atomic<std::uint64_t> spoken_{0};
  std::atomic<std::uint64_t> cancelled_{0};
  std::atomic<std::uint64_t> inboxDropped_{0};
  std::atomic<std::uint64_t> flushedDropped_{0};
  std::atomic<std::uint64_t> staleDropped_{0};
  std::atomic<std::uint64_t> overflowDropped_{0};
  std::atomic<std::uint64_t> expiredDropped_{0};  // Caught by the pre-playback check.
  std::atomic<std::uint64_t> queueExpired_{0};    // Expired while still in the queue.
  std::atomic<std::uint64_t> engineFailures_{0};
  std::atomic<std::uint64_t> policyRejected_{0};
  std::atomic<float> lastSynthMs_{0.0f};
  std::atomic<float> maxSynthMs_{0.0f};
  std::atomic<float> lastFirstChunkMs_{0.0f};
  std::atomic<float> maxFirstChunkMs_{0.0f};

  // pollIndicator-owned.
  std::uint64_t indicatorFrames_ = 0;
  TimeMs lastAdvanceMs_ = INT64_MIN / 2;

  std::thread thread_;
};

// Monotonic clock suitable for ClockFn.
TimeMs monotonicMs() noexcept;

}  // namespace bstts
