#include "Speech/Runtime.hpp"

#include <unistd.h>

#include <cstdio>
#include <iterator>

#include "Config.hpp"
#include "logging.hpp"

extern "C" cst_voice_struct* register_cmu_us_kal16(const char* voxdir);
extern "C" cst_voice_struct* register_cmu_us_slt(const char* voxdir);
extern "C" cst_voice_struct* register_cmu_us_rms(const char* voxdir);

namespace StandaloneStreamChat::Speech {
    namespace {
        using bstts::TimeMs;

        // All supported voices run at 16 kHz or lower, so the longest utterance fits in 1 MB.
        constexpr std::size_t kCapacitySamples = 16000 * bstts::kMaxUtteranceCapMs / 1000;
        constexpr TimeMs kStatsIntervalMs = 30'000;

        // In kVoices order.
        constexpr bstts::FliteEngine::Voice kFliteVoices[] = {
            {"cmu_us_kal16", &register_cmu_us_kal16},
            {"cmu_us_slt", &register_cmu_us_slt},
            {"cmu_us_rms", &register_cmu_us_rms},
        };
        static_assert(std::size(kFliteVoices) == kVoices.size());

        // The output limiter catches the peaks that the make-up gain pushes past full scale.
        float outputGain(Settings const& settings) { return settings.volume * kVoices[settings.voice].gain; }

        bstts::PolicyConfig policyFrom(Settings const& settings) {
            bstts::PolicyConfig policy;
            policy.rate = settings.rate;
            policy.speakName = settings.speakName;
            policy.speakPlatform = settings.speakPlatform;
            policy.mode = settings.prefixOnly ? bstts::ReadingMode::PrefixOnly : bstts::ReadingMode::AllChat;
            policy.userCooldownMs = static_cast<TimeMs>(settings.userCooldownSeconds) * 1000;
            policy.maxChars = static_cast<std::size_t>(settings.maxChars);
            policy.maxUtteranceMs = bstts::utteranceCapFor(policy);
            return policy;
        }

        bstts::ServiceConfig makeConfig(Settings const& settings) {
            bstts::ServiceConfig config;
            config.policy = policyFrom(settings);
            config.pauseWithGame = settings.pauseWithGame;
            config.betweenSongsOnly = settings.betweenSongsOnly;
            return config;
        }

        long readRssKb() {
            // Worker thread only, at a low rate: this does file I/O.
            FILE* file = std::fopen("/proc/self/statm", "r");
            if (file == nullptr)
                return -1;
            long total = 0;
            long resident = 0;
            int const read = std::fscanf(file, "%ld %ld", &total, &resident);
            std::fclose(file);
            return read == 2 ? resident * (sysconf(_SC_PAGESIZE) / 1024) : -1;
        }
    }

    std::atomic<Runtime*> Runtime::instance_{nullptr};

    Runtime& Runtime::create() {
        // The Unity PCM callback can still hold this address when the worker is stopped.
        auto* runtime = new Runtime();
        instance_.store(runtime, std::memory_order_release);
        return *runtime;
    }

    void Runtime::shutdown() {
        if (auto* runtime = instance_.exchange(nullptr, std::memory_order_acq_rel)) {
            runtime->service_.disableSpeech();
            runtime->service_.stop();
        }
    }

    Settings& Runtime::settings() noexcept { return GetConfig().speech; }

    Runtime::Runtime()
        : engine_(kFliteVoices, std::size(kFliteVoices), static_cast<std::size_t>(settings().voice)),
          output_(kCapacitySamples),
          service_(makeConfig(settings()), engine_, output_, &bstts::monotonicMs) {
        output_.setVolume(outputGain(settings()));
        service_.setRate(settings().rate);
        service_.setTickHook([this](TimeMs now) { onWorkerTick(now); });
        INFO("Starting speech service with voice {}", kVoices[settings().voice].id);
        service_.start();
    }

    void Runtime::applySettings() {
        Settings const& s = settings();
        engine_.selectVoice(static_cast<std::size_t>(s.voice));
        output_.setVolume(outputGain(s));
        service_.setRate(s.rate);
        service_.updatePolicy(policyFrom(s));
        service_.setPauseWithGame(s.pauseWithGame);
        service_.setBetweenSongsOnly(s.betweenSongsOnly);
        // Turning this off must also release speech that it is holding right now.
        if (!s.protectiveMode)
            service_.setProtective(false);
    }

    void Runtime::onWorkerTick(TimeMs now) {
        if (now - lastStatsMs_ >= kStatsIntervalMs) {
            lastStatsMs_ = now;
            logStats();
        }
    }

    void Runtime::noteAudioCallback(float microseconds) noexcept {
        // A syscall, but this runs only a few times per second.
        int const tid = gettid();
        if (firstAudioThreadId_.load(std::memory_order_relaxed) == 0)
            firstAudioThreadId_.store(tid, std::memory_order_relaxed);
        lastAudioThreadId_.store(tid, std::memory_order_relaxed);
        if (tid == mainThreadId_.load(std::memory_order_relaxed))
            audioCallsOnMain_.fetch_add(1, std::memory_order_relaxed);
        if (microseconds > maxAudioCallbackUs_.load(std::memory_order_relaxed))
            maxAudioCallbackUs_.store(microseconds, std::memory_order_relaxed);
    }

    void Runtime::noteMainThread() noexcept {
        if (mainThreadId_.load(std::memory_order_relaxed) == 0)
            mainThreadId_.store(gettid(), std::memory_order_relaxed);
    }

    void Runtime::noteGateCall(float microseconds) noexcept {
        gateCalls_.fetch_add(1, std::memory_order_relaxed);
        if (microseconds > maxGateCallUs_.load(std::memory_order_relaxed))
            maxGateCallUs_.store(microseconds, std::memory_order_relaxed);
    }

    void Runtime::logStats() {
        bstts::ServiceStats const stats = service_.stats();
        INFO("Speech stats spoken={} cancelled={} rejected={} overflow={} expired={} stale={} "
             "flushed={} inbox={} engine_fail={} queued={} | synth_ms last={:.1f} max={:.1f} "
             "first_chunk_ms last={:.1f} max={:.1f} | audio calls={} requested={} max_frames={} "
             "advanced={} underrun={} cb_max_us={:.0f} | tid main={} audio_first={} audio_last={} "
             "on_main={} | source_calls={} max_us={:.0f} | hold={} gates={} muted={} current={} rss_kb={}",
             stats.spoken, stats.cancelled, stats.policyRejected, stats.overflowDropped,
             stats.expiredDropped, stats.staleDropped, stats.flushedDropped,
             stats.inboxDropped, stats.engineFailures, service_.queuedCount(), stats.lastSynthMs,
             stats.maxSynthMs, stats.lastFirstChunkMs, stats.maxFirstChunkMs, output_.renderCalls(),
             output_.framesRequested(), output_.maxRenderFrames(), output_.framesAdvanced(),
             output_.underrunFrames(), maxAudioCallbackUs_.load(std::memory_order_relaxed),
             mainThreadId_.load(std::memory_order_relaxed),
             firstAudioThreadId_.load(std::memory_order_relaxed),
             lastAudioThreadId_.load(std::memory_order_relaxed),
             audioCallsOnMain_.load(std::memory_order_relaxed),
             gateCalls_.load(std::memory_order_relaxed), maxGateCallUs_.load(std::memory_order_relaxed),
             output_.holdBits(), service_.gateBits(), service_.isMuted(), service_.canSkip(), readRssKb());
    }

}  // namespace StandaloneStreamChat::Speech
