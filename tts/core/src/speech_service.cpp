#include "bstts/speech_service.hpp"

#include <algorithm>
#include <chrono>

#if defined(__ANDROID__) || defined(__linux__)
#include <pthread.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace bstts {
namespace {

constexpr TimeMs kPollPlayingMs = 50;   // Audio callbacks cannot signal, so playback is polled.
constexpr TimeMs kPollHeldMs = 100;     // Control changes wake the worker directly.
constexpr TimeMs kPollBlockedMs = 200;  // Pending text must still expire on time.
constexpr TimeMs kIdleWaitMs = 1000;    // Woken by new messages; this is only a backstop.
constexpr TimeMs kStopAckTimeoutMs = 100;  // How long to let a stop fade before reclaiming.
constexpr TimeMs kIndicatorHoldMs = 400;   // Spans the gaps between chunked audio callbacks.

float elapsedMs(std::chrono::steady_clock::time_point since) noexcept {
  return std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - since).count();
}

void storeMax(std::atomic<float>& target, float value) noexcept {
  if (value > target.load(std::memory_order_relaxed)) {
    target.store(value, std::memory_order_relaxed);
  }
}

// The configured limits suit utterances at the shortest cap. A longer cap adds the same time
// to both, or a long message would expire, or be pushed out by, everything waiting with it.
QueueLimits limitsFor(QueueLimits limits, const PolicyConfig& policy) noexcept {
  const TimeMs extra = std::max<TimeMs>(policy.maxUtteranceMs - kMinUtteranceCapMs, 0);
  limits.maxAgeMs += extra;
  limits.maxBacklogMs += extra;
  return limits;
}

}  // namespace

TimeMs monotonicMs() noexcept {
  const auto now = std::chrono::steady_clock::now().time_since_epoch();
  return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

// Receives engine output for one utterance and decides when it becomes audible.
class SpeechService::EngineSink final : public ISampleSink {
 public:
  EngineSink(SpeechService& service, const SpeechItem& item, std::uint64_t id,
             std::size_t preRollSamples) noexcept
      : service_(service), item_(item), id_(id), preRollSamples_(preRollSamples) {}

  bool onSamples(const std::int16_t* samples, std::size_t count) override {
    if (firstChunkMs < 0.0f) firstChunkMs = elapsedMs(start_);
    if (service_.output_.isStopRequested(id_)) return false;
    const std::size_t accepted = service_.output_.write(samples, count);
    if (!service_.published_ && service_.output_.writtenSamples() >= preRollSamples_ &&
        !publishIfStillWanted()) {
      return false;
    }
    return accepted == count;  // A short write means the utterance reached its cap.
  }

  // The second of the two required checks, made right before anything becomes audible.
  bool publishIfStillWanted() noexcept {
    if (!service_.preflight(item_, service_.clock_())) {
      service_.output_.requestStop(id_);
      return false;
    }
    service_.output_.publish();
    service_.published_ = true;
    return true;
  }

  float firstChunkMs = -1.0f;

 private:
  SpeechService& service_;
  const SpeechItem& item_;
  const std::uint64_t id_;
  const std::size_t preRollSamples_;
  const std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
};

SpeechService::SpeechService(ServiceConfig config, ITtsEngine& engine, SpeechOutput& output,
                             ClockFn clock)
    : config_(std::move(config)),
      engine_(engine),
      output_(output),
      clock_(clock),
      policy_(config_.policy),
      queue_(limitsFor(config_.queue, config_.policy)) {
  rate_.store(config_.policy.rate, std::memory_order_relaxed);
  pauseWithGame_.store(config_.pauseWithGame, std::memory_order_relaxed);
  betweenSongsOnly_.store(config_.betweenSongsOnly, std::memory_order_relaxed);
}

SpeechService::~SpeechService() { stop(); }

void SpeechService::start() {
  if (thread_.joinable()) return;
  thread_ = std::thread([this] { threadMain(); });
}

void SpeechService::stop() {
  {
    std::lock_guard lock(mutex_);
    stopRequested_ = true;
  }
  wakeup_.notify_all();
  if (thread_.joinable()) thread_.join();
}

void SpeechService::threadMain() {
#if defined(__ANDROID__) || defined(__linux__)
  // Below the game's normal priority. Nice 10 is Android's THREAD_PRIORITY_BACKGROUND.
  // No core pinning: core numbers are not something to assume on these devices.
  pthread_setname_np(pthread_self(), "BSTTS-speech");
  setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 10);
#endif
  initializeEngine();

  std::unique_lock lock(mutex_);
  while (!stopRequested_) {
    lock.unlock();
    const TimeMs waitMs = step(clock_());
    lock.lock();
    wakeup_.wait_for(lock, std::chrono::milliseconds(waitMs), [this] {
      return stopRequested_ || !inbox_.empty() || !controlInbox_.empty() ||
             wakeRequested_.exchange(false, std::memory_order_relaxed);
    });
  }
}

void SpeechService::wake() noexcept {
  // Deliberately takes no lock, so that the main thread can never block on the worker.
  // A wakeup that races with the worker going to sleep costs at most one wait interval,
  // and control effects do not depend on it: they act through atomics immediately.
  wakeRequested_.store(true, std::memory_order_relaxed);
  wakeup_.notify_one();
}

bool SpeechService::initializeEngine() {
  const bool ok = engine_.initialize();
  if (ok) {
    engineReady_.store(true, std::memory_order_release);
  } else {
    setGate(kGateEngineDisabled, true);
  }
  return ok;
}

void SpeechService::setGate(std::uint32_t bit, bool on) noexcept {
  if (on) {
    gates_.fetch_or(bit, std::memory_order_relaxed);
  } else {
    gates_.fetch_and(~bit, std::memory_order_relaxed);
  }
}

void SpeechService::submit(ChatMessage message) {
  {
    std::lock_guard lock(mutex_);
    if (inbox_.size() >= config_.maxInbox) {
      inbox_.pop_front();
      inboxDropped_.fetch_add(1, std::memory_order_relaxed);
    }
    inbox_.push_back(std::move(message));
  }
  wakeup_.notify_one();
}

void SpeechService::updatePolicy(PolicyConfig policy) {
  {
    std::lock_guard lock(mutex_);
    pendingPolicy_ = std::move(policy);
  }
  wake();
}

void SpeechService::speakTest(std::string text) {
  {
    std::lock_guard lock(mutex_);
    pendingTest_ = std::move(text);
  }
  wake();
}

void SpeechService::stopCurrentIfMatches(const ChatClearEvent& event) noexcept {
  const std::uint64_t id = currentId_.load(std::memory_order_acquire);
  if (id == 0) return;
  const std::uint64_t channelKey = channelKeyOf(event.platform, event.channelId);
  bool matches = false;
  switch (event.kind) {
    case ClearKind::Message:
      matches = currentMessageKey_.load(std::memory_order_relaxed) ==
                messageKeyOf(event.platform, event.channelId, event.targetId);
      break;
    case ClearKind::User:
      matches = currentChannelKey_.load(std::memory_order_relaxed) == channelKey &&
                currentAuthorKey_.load(std::memory_order_relaxed) ==
                    authorKeyOf(event.platform, event.targetId);
      break;
    case ClearKind::Channel:
      matches = currentChannelKey_.load(std::memory_order_relaxed) == channelKey;
      break;
  }
  if (matches) output_.requestStop(id);
}

void SpeechService::submitClear(ChatClearEvent event) {
  // Acted on here, not after the inbox drains: synthesis may be occupying the worker, and
  // a delivered deletion has to silence audio within the 250 ms cancellation target. It is
  // queued first, so that either speak() finds it or the check below finds the utterance.
  {
    std::lock_guard lock(mutex_);
    if (controlInbox_.size() >= config_.maxControlInbox) controlInbox_.pop_front();
    controlInbox_.push_back(event);
  }
  stopCurrentIfMatches(event);
  wakeup_.notify_one();
}

void SpeechService::setSessionGeneration(Platform platform, std::uint32_t generation) noexcept {
  sessionGeneration_[static_cast<std::size_t>(platform)].store(generation,
                                                               std::memory_order_relaxed);
}

void SpeechService::setUserPaused(bool paused) noexcept {
  output_.setHoldBit(SpeechOutput::kHoldUser, paused);
  wake();
}

bool SpeechService::isUserPaused() const noexcept {
  return (output_.holdBits() & SpeechOutput::kHoldUser) != 0;
}

void SpeechService::skip() noexcept {
  const std::uint64_t id = currentId_.load(std::memory_order_acquire);
  if (id == 0) return;  // The panel disables skip when idle; a stray press does nothing.
  output_.requestStop(id);
  commands_.fetch_or(kCmdSkip, std::memory_order_relaxed);
  wake();
}

void SpeechService::clearQueue() noexcept {
  const std::uint64_t id = currentId_.load(std::memory_order_acquire);
  if (id != 0) output_.requestStop(id);
  commands_.fetch_or(kCmdFlush, std::memory_order_relaxed);
  wake();
}

void SpeechService::setOff(bool off) noexcept {
  setGate(kGateOff, off);
  if (off) clearQueue();
  wake();
}

void SpeechService::disableSpeech() noexcept {
  setGate(kGateEngineDisabled, true);
  clearQueue();
}

void SpeechService::setGamePaused(bool paused) noexcept {
  gamePaused_.store(paused, std::memory_order_relaxed);
  output_.setHoldBit(SpeechOutput::kHoldGame, paused && pauseWithGame_.load(std::memory_order_relaxed));
  wake();
}

void SpeechService::setInSong(bool inSong) noexcept {
  inSong_.store(inSong, std::memory_order_relaxed);
  setGate(kGateSongBlocked, inSong && betweenSongsOnly_.load(std::memory_order_relaxed));
  wake();
}

void SpeechService::setPauseWithGame(bool pauseWithGame) noexcept {
  pauseWithGame_.store(pauseWithGame, std::memory_order_relaxed);
  setGamePaused(isGamePaused());
}

void SpeechService::setBetweenSongsOnly(bool betweenSongsOnly) noexcept {
  betweenSongsOnly_.store(betweenSongsOnly, std::memory_order_relaxed);
  setInSong(isInSong());
}

void SpeechService::setProtective(bool protective) noexcept {
  setGate(kGateProtective, protective);
  wake();
}

bool SpeechService::isEngineDisabled() const noexcept {
  return (gates_.load(std::memory_order_relaxed) & kGateEngineDisabled) != 0;
}

Indicator SpeechService::pollIndicator(TimeMs now) noexcept {
  const std::uint64_t frames = output_.framesAdvanced();
  if (frames != indicatorFrames_) {
    indicatorFrames_ = frames;
    lastAdvanceMs_ = now;
  }
  if (isMuted()) return Indicator::Muted;
  const std::uint32_t gates = gates_.load(std::memory_order_relaxed);
  if (output_.holdBits() != 0) return Indicator::Paused;
  const bool advancing = now - lastAdvanceMs_ <= kIndicatorHoldMs;
  if (advancing && currentId_.load(std::memory_order_relaxed) != 0) return Indicator::Speaking;
  if (gates & (kGateProtective | kGateSongBlocked | kGateEngineDisabled)) return Indicator::Waiting;
  return Indicator::Idle;
}

ServiceStats SpeechService::stats() const noexcept {
  ServiceStats out;
  out.spoken = spoken_.load(std::memory_order_relaxed);
  out.cancelled = cancelled_.load(std::memory_order_relaxed);
  out.inboxDropped = inboxDropped_.load(std::memory_order_relaxed);
  out.flushedDropped = flushedDropped_.load(std::memory_order_relaxed);
  out.staleDropped = staleDropped_.load(std::memory_order_relaxed);
  out.overflowDropped = overflowDropped_.load(std::memory_order_relaxed);
  out.expiredDropped = expiredDropped_.load(std::memory_order_relaxed) +
                       queueExpired_.load(std::memory_order_relaxed);
  out.engineFailures = engineFailures_.load(std::memory_order_relaxed);
  out.policyRejected = policyRejected_.load(std::memory_order_relaxed);
  out.lastSynthMs = lastSynthMs_.load(std::memory_order_relaxed);
  out.maxSynthMs = maxSynthMs_.load(std::memory_order_relaxed);
  out.lastFirstChunkMs = lastFirstChunkMs_.load(std::memory_order_relaxed);
  out.maxFirstChunkMs = maxFirstChunkMs_.load(std::memory_order_relaxed);
  return out;
}

void SpeechService::drainControl(TimeMs now) {
  std::deque<ChatClearEvent> events;
  {
    std::lock_guard lock(mutex_);
    events.swap(controlInbox_);
  }
  for (const ChatClearEvent& event : events) {
    policy_.noteClear(event, now);
    const std::uint64_t channelKey = channelKeyOf(event.platform, event.channelId);
    switch (event.kind) {
      case ClearKind::Message:
        queue_.removeMessage(messageKeyOf(event.platform, event.channelId, event.targetId));
        break;
      case ClearKind::User:
        queue_.removeUser(channelKey, authorKeyOf(event.platform, event.targetId));
        break;
      case ClearKind::Channel:
        queue_.removeChannel(channelKey);
        break;
    }
    // Also catches an utterance that started after submitClear() looked at it.
    stopCurrentIfMatches(event);
  }
}

void SpeechService::drainInbox(TimeMs now) {
  std::deque<ChatMessage> messages;
  {
    std::lock_guard lock(mutex_);
    messages.swap(inbox_);
  }
  for (const ChatMessage& message : messages) {
    Verdict verdict = Verdict::Accepted;
    std::optional<SpeechItem> item = policy_.evaluate(message, now, verdict);
    if (item) {
      queue_.push(std::move(*item));
    } else {
      policyRejected_.fetch_add(1, std::memory_order_relaxed);
    }
  }
}

bool SpeechService::preflight(const SpeechItem& item, TimeMs now) {
  if (item.sessionGeneration !=
      sessionGeneration_[static_cast<std::size_t>(item.platform)].load(std::memory_order_relaxed)) {
    staleDropped_.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  if (now - item.originMs > queue_.limits().maxAgeMs) {
    expiredDropped_.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  return !policy_.isMessageDeleted(item.messageKey, now);
}

bool SpeechService::canStartNew(TimeMs now) const noexcept {
  if (output_.holdBits() != 0) return false;
  if (gates_.load(std::memory_order_relaxed) != 0) return false;
  return now - lastEndMs_ >= config_.minGapMs;
}

void SpeechService::endCurrent(bool cancelled, TimeMs now) {
  output_.release();
  currentId_.store(0, std::memory_order_release);
  (cancelled ? cancelled_ : spoken_).fetch_add(1, std::memory_order_relaxed);
  published_ = false;
  stopSeenAtMs_ = -1;
  lastEndMs_ = skipWaivesGap_ ? now - config_.minGapMs : now;
  skipWaivesGap_ = false;
}

void SpeechService::serviceCurrent(TimeMs now) {
  const std::uint64_t id = currentId_.load(std::memory_order_relaxed);
  if (output_.isDone(id)) {
    endCurrent(output_.isStopRequested(id), now);
    return;
  }
  if (output_.isStopRequested(id)) {
    if (stopSeenAtMs_ < 0) stopSeenAtMs_ = now;
    // Normally render finishes the fade and sets isDone. Audio might not be running at
    // all, such as during an app suspend, so this cannot wait on it indefinitely.
    if (now - stopSeenAtMs_ >= kStopAckTimeoutMs) endCurrent(true, now);
  }
}

void SpeechService::speak(SpeechItem item, TimeMs now) {
  if (!preflight(item, now)) return;

  const std::uint64_t id = ++nextId_;
  currentPlatform_ = item.platform;
  currentMessageKey_.store(item.messageKey, std::memory_order_relaxed);
  currentChannelKey_.store(item.channelKey, std::memory_order_relaxed);
  currentAuthorKey_.store(item.authorKey, std::memory_order_relaxed);
  currentId_.store(id, std::memory_order_release);

  const int sampleRate = engine_.sampleRate();
  const std::size_t maxSamples = static_cast<std::size_t>(
      static_cast<std::int64_t>(sampleRate) * policy_.config().maxUtteranceMs / 1000);
  const std::size_t preRoll = std::min(
      maxSamples, static_cast<std::size_t>(static_cast<std::int64_t>(sampleRate) * config_.preRollMs / 1000));

  output_.begin(id, maxSamples);
  published_ = false;
  // A clear that arrived after this step drained them saw nothing playing.
  drainControl(now);

  SynthOptions options;
  options.rate = rate_.load(std::memory_order_relaxed);

  EngineSink sink(*this, item, id, preRoll);
  const auto synthStart = std::chrono::steady_clock::now();
  const SynthStatus status = engine_.synthesize(item.text.c_str(), options, sink);
  const float synthMs = elapsedMs(synthStart);

  lastSynthMs_.store(synthMs, std::memory_order_relaxed);
  storeMax(maxSynthMs_, synthMs);
  if (sink.firstChunkMs >= 0.0f) {
    lastFirstChunkMs_.store(sink.firstChunkMs, std::memory_order_relaxed);
    storeMax(maxFirstChunkMs_, sink.firstChunkMs);
  }

  if (status == SynthStatus::Failed) {
    engineFailures_.fetch_add(1, std::memory_order_relaxed);
    if (++consecutiveFailures_ >= config_.maxEngineFailures) setGate(kGateEngineDisabled, true);
    output_.requestStop(id);
  } else {
    consecutiveFailures_ = 0;
  }

  // A short message can finish before reaching the pre-roll threshold.
  if (!published_ && !output_.isStopRequested(id) && output_.writtenSamples() > 0) {
    sink.publishIfStillWanted();
  }
  output_.finishWriting();

  const TimeMs after = clock_();
  if (!published_) {
    // Nothing became audible, so there is no render call to wait for.
    endCurrent(true, after);
  }
}

TimeMs SpeechService::step(TimeMs now) {
  if (tickHook_) tickHook_(now);

  const std::uint32_t commands = commands_.exchange(0, std::memory_order_relaxed);
  if (commands & kCmdSkip) skipWaivesGap_ = true;
  if (commands & kCmdFlush) {
    flushedDropped_.fetch_add(queue_.clear(), std::memory_order_relaxed);
    std::lock_guard lock(mutex_);
    flushedDropped_.fetch_add(inbox_.size(), std::memory_order_relaxed);
    inbox_.clear();
    pendingTest_.reset();
  }

  std::optional<PolicyConfig> newPolicy;
  std::optional<std::string> testText;
  {
    std::lock_guard lock(mutex_);
    newPolicy.swap(pendingPolicy_);
    testText.swap(pendingTest_);
  }
  if (newPolicy) {
    queue_.setLimits(limitsFor(config_.queue, *newPolicy));
    policy_.setConfig(std::move(*newPolicy));
  }
  if (testText) {
    SpeechItem item;
    item.platform = Platform::Twitch;
    item.originMs = now;
    item.estimatedMs = std::min<TimeMs>(
        policy_.config().maxUtteranceMs,
        static_cast<TimeMs>(static_cast<float>(testText->size()) * policy_.config().msPerChar));
    item.sessionGeneration = sessionGeneration_[0].load(std::memory_order_relaxed);
    item.text = std::move(*testText);
    queue_.push(std::move(item));
  }

  drainControl(now);
  drainInbox(now);

  for (std::size_t i = 0; i < kPlatformCount; ++i) {
    const std::uint32_t generation = sessionGeneration_[i].load(std::memory_order_relaxed);
    if (generation != appliedGeneration_[i]) {
      appliedGeneration_[i] = generation;
      staleDropped_.fetch_add(queue_.removeStaleSession(static_cast<Platform>(i), generation),
                              std::memory_order_relaxed);
      // The old channel's message may be playing, or held by a pause. A test sample has no key.
      const std::uint64_t id = currentId_.load(std::memory_order_relaxed);
      if (id != 0 && currentPlatform_ == static_cast<Platform>(i) &&
          currentMessageKey_.load(std::memory_order_relaxed) != 0) {
        output_.requestStop(id);
      }
    }
  }

  queue_.expire(now);

  if (currentId_.load(std::memory_order_relaxed) != 0) serviceCurrent(now);

  if (currentId_.load(std::memory_order_relaxed) == 0 && !queue_.empty() &&
      engineReady_.load(std::memory_order_acquire) && canStartNew(now)) {
    std::optional<SpeechItem> item = queue_.pop();
    if (item) speak(std::move(*item), now);
  }

  queued_.store(static_cast<std::uint32_t>(queue_.size()), std::memory_order_relaxed);
  overflowDropped_.store(queue_.overflowDropped(), std::memory_order_relaxed);
  queueExpired_.store(queue_.expiredDropped(), std::memory_order_relaxed);

  if (currentId_.load(std::memory_order_relaxed) != 0) {
    return output_.holdBits() != 0 ? kPollHeldMs : kPollPlayingMs;
  }
  if (!queue_.empty()) return kPollBlockedMs;
  return kIdleWaitMs;
}

}  // namespace bstts
