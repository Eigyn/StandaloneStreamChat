#pragma once

#include <atomic>
#include <cstdint>

#include "Speech/FliteEngine.hpp"
#include "Speech/SettingsData.hpp"
#include "bstts/speech_output.hpp"
#include "bstts/speech_service.hpp"

namespace StandaloneStreamChat::Speech {

    // Owns the speech objects for the life of the process. Created once in a menu, so that
    // no buffers, threads or voice data are set up during a song.
    class Runtime {
       public:
        static Runtime* get() noexcept { return instance_.load(std::memory_order_acquire); }
        static Runtime& create();
        static void shutdown();

        bstts::SpeechService& service() noexcept { return service_; }
        bstts::SpeechOutput& output() noexcept { return output_; }
        // Main thread only. The TTS part of the mod's config.
        Settings& settings() noexcept;
        // Only valid once service().isEngineReady() is true.
        int sampleRate() const noexcept { return engine_.sampleRate(); }

        // Main thread. Applies settings() straight away; saving is up to the caller.
        void applySettings();

        // Records which threads Unity runs the audio callback on, and how long it takes. The
        // callback's cost only counts against the frame budget if it runs on the main thread.
        void noteAudioCallback(float microseconds) noexcept;
        void noteMainThread() noexcept;
        // How long the direct AudioSource calls took, since they run on the main thread.
        void noteGateCall(float microseconds) noexcept;

       private:
        Runtime();
        void onWorkerTick(bstts::TimeMs now);
        void logStats();

        static std::atomic<Runtime*> instance_;

        bstts::FliteEngine engine_;
        bstts::SpeechOutput output_;
        bstts::SpeechService service_;
        bstts::TimeMs lastStatsMs_ = 0;
        std::atomic<int> firstAudioThreadId_{0};
        std::atomic<int> lastAudioThreadId_{0};
        std::atomic<int> mainThreadId_{0};
        std::atomic<std::uint64_t> audioCallsOnMain_{0};
        std::atomic<float> maxAudioCallbackUs_{0.0f};
        std::atomic<float> maxGateCallUs_{0.0f};
        std::atomic<std::uint32_t> gateCalls_{0};
    };

}  // namespace StandaloneStreamChat::Speech
