#include "Speech/SpeechHost.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <functional>

#include "Compat.hpp"
#ifdef SSC_BS_1_40
#include "GlobalNamespace/AudioManagerSO.hpp"
#else
#include "GlobalNamespace/AudioManagerConfigSO.hpp"
#endif
#include "Speech/ControlBar.hpp"
#include "Speech/Runtime.hpp"
#include "UnityEngine/Audio/AudioMixer.hpp"
#include "UnityEngine/GameObject.hpp"
#include "UnityEngine/HideFlags.hpp"
#include "UnityEngine/Object.hpp"
#include "UnityEngine/Resources.hpp"
#include "UnityEngine/Time.hpp"
#include "bstts/load_monitor.hpp"
#include "custom-types/shared/delegate.hpp"
#include "logging.hpp"

DEFINE_TYPE(StandaloneStreamChat, SpeechHost);

namespace {
    using StandaloneStreamChat::Speech::Runtime;

    constexpr float kUiPollMs = 100.0f;

    // The loop length of the streaming clip. It has no audible effect, because the callback
    // supplies every sample, but a longer clip avoids any wrap-around handling in the engine.
    constexpr int kClipSeconds = 10;

    enum class SourceState { Playing, Paused, Stopped };

    // Main thread, in a menu. The game's own audio mixer, which song music, menu music and
    // sound effects all play through.
    UnityEngine::Audio::AudioMixer* FindGameMixer() {
#ifdef SSC_BS_1_40
        auto managers = UnityEngine::Resources::FindObjectsOfTypeAll<GlobalNamespace::AudioManagerSO*>();
        auto mixer = managers.size() != 0 ? managers[0]->_audioMixer : nullptr;
#else
        auto configs = UnityEngine::Resources::FindObjectsOfTypeAll<GlobalNamespace::AudioManagerConfigSO*>();
        auto mixer = configs.size() != 0 ? configs[0]->get_audioMixer() : nullptr;
#endif
        if (!mixer)
            WARNING("Speech: no game audio mixer found for music ducking");
        return mixer.ptr();
    }

    // Lowers one level of the game's mixer while speech plays. The game's own level is read
    // before each duck and put back after it. While ducked, a level the game sets itself (its
    // adaptive sound effect volume does) becomes the new base, so the duck stays on top of it.
    // Frames with no duck touch nothing; ducked frames read the level once.
    class MixerDucker {
       public:
        // Main thread, in a menu.
        void find(UnityEngine::Audio::AudioMixer* mixer) {
            if (mixer == nullptr)
                return;
            // Created once and never collected, so ducking allocates nothing during a song.
#ifdef SSC_BS_1_40
            parameter_ = il2cpp_utils::newcsstr<il2cpp_utils::CreationType::Manual>("MusicVolume");
#else
            static ConstString parameter{u"MusicVolume"};
            parameter_ = StringW(parameter);
#endif
            float level = 0.0f;
            if (!mixer->GetFloat(parameter_, level)) {
                WARNING("Speech: the game's mixer has no MusicVolume level");
                return;
            }
            mixer_ = mixer;
            INFO("Speech: ducking MusicVolume, now {:.1f} dB", level);
        }

        // 1 = the game's level. Follows the duck even when the mixer level is unavailable.
        float gain() const noexcept { return gain_; }

        // Main thread, every frame. `amount` is how much quieter it gets, 0 to 1.
        void update(bool speaking, float amount, float frameMs) {
            float const target = speaking ? 1.0f - amount : 1.0f;
            if (gain_ == target && !ducked_)
                return;
            // About 0.15 s to duck and 0.6 s to come back, so speech starts clear and the game
            // returns without a jump.
            gain_ = target < gain_ ? std::max(target, gain_ - frameMs / 150.0f) : std::min(target, gain_ + frameMs / 600.0f);
            float level = 0.0f;
            if (!mixer_ || !mixer_->GetFloat(parameter_, level))
                return;
            if (!ducked_ || std::abs(level - setDb_) > 0.01f)
                baselineDb_ = level;  // the game's level, at the start of a duck or changed by the game since
            if (gain_ >= 1.0f) {
                mixer_->SetFloat(parameter_, baselineDb_);
                ducked_ = false;
                return;
            }
            setDb_ = baselineDb_ + 20.0f * std::log10(std::max(gain_, 0.0001f));
            if (std::abs(level - setDb_) > 0.01f)
                mixer_->SetFloat(parameter_, setDb_);
            ducked_ = true;
        }

       private:
        StandaloneStreamChat::SafeUnityPtr<UnityEngine::Audio::AudioMixer*> mixer_;
        StringW parameter_;
        float baselineDb_ = 0.0f;
        float setDb_ = 0.0f;
        float gain_ = 1.0f;  // 1 = the game's level
        bool ducked_ = false;
    };

    struct HostState {
        bstts::LoadMonitor monitor;
        StandaloneStreamChat::Speech::ControlBar bar;
        MixerDucker musicDucker;
        bool speaking = false;
        float uiElapsedMs = 0.0f;
        bool audioStarted = false;
        bool barCreated = false;
        bool failed = false;
        SourceState sourceState = SourceState::Playing;
        bstts::SpeechOutput::UtteranceId appliedStopFloor = 0;
        bool appliedMuted = false;
    };

    float microsecondsSince(std::chrono::steady_clock::time_point start) noexcept {
        return std::chrono::duration<float, std::micro>(std::chrono::steady_clock::now() - start).count();
    }

    // Unity pulls audio in chunks of up to 256 ms ahead of playback, so stopping the callback's
    // output is not enough: everything already delivered would keep playing, missing the 250 ms
    // cancellation target. This acts on the source itself, and costs only three atomic loads on a
    // frame where nothing changed. Pause keeps delivered audio for resume, Stop flushes it, and
    // mute silences the source while it keeps playing, so speech carries on in real time.
    void applyAudioGate(HostState& host, UnityEngine::AudioSource* source, Runtime& runtime) {
        bstts::SpeechOutput& output = runtime.output();
        bool const held = output.holdBits() != 0;
        auto const stopFloor = output.stopFloor();
        bool const muted = runtime.service().isMuted();
        bool const stopRequested = stopFloor != host.appliedStopFloor;
        bool const wantPaused = held && host.sourceState == SourceState::Playing;
        bool const wantResumed = !held && host.sourceState != SourceState::Playing;
        bool const muteChanged = muted != host.appliedMuted;
        if (!stopRequested && !wantPaused && !wantResumed && !muteChanged)
            return;

        auto const start = std::chrono::steady_clock::now();
        if (muteChanged) {
            host.appliedMuted = muted;
            source->set_mute(muted);
        }
        if (stopRequested) {
            host.appliedStopFloor = stopFloor;
            source->Stop();
            host.sourceState = SourceState::Stopped;
        }
        if (held) {
            // A source that was just stopped stays stopped until resume, with nothing left to replay.
            if (host.sourceState == SourceState::Playing) {
                source->Pause();
                host.sourceState = SourceState::Paused;
            }
        } else if (host.sourceState == SourceState::Paused) {
            source->UnPause();
            host.sourceState = SourceState::Playing;
        } else if (host.sourceState == SourceState::Stopped) {
            source->Play();
            host.sourceState = SourceState::Playing;
        }
        runtime.noteGateCall(microsecondsSince(start));
    }

    // One host exists per process. Allocated in create(), because the bar's members use
    // il2cpp handles and so must not be constructed while the library is still loading.
    HostState* gHost = nullptr;
}

float StandaloneStreamChat::Speech::DuckGain() noexcept { return gHost != nullptr ? gHost->musicDucker.gain() : 1.0f; }

StandaloneStreamChat::SpeechHost* StandaloneStreamChat::SpeechHost::create() {
    gHost = new HostState();
    auto* object = UnityEngine::GameObject::New_ctor("StandaloneStreamChat_Speech");
    UnityEngine::Object::DontDestroyOnLoad(object);
    return object->AddComponent<StandaloneStreamChat::SpeechHost*>();
}

void StandaloneStreamChat::SpeechHost::startAudio() {
    Runtime* runtime = Runtime::get();
    bstts::SpeechOutput* output = &runtime->output();

    // Invoked on Unity's audio path. It has to stay free of allocation, locks and Unity calls:
    // render() guarantees that, and ArrayW only wraps the array Unity passes in.
    std::function<void(ArrayW<float_t>)> onRead = [runtime, output](ArrayW<float_t> data) {
        auto const start = std::chrono::steady_clock::now();
        output->render(data.begin(), data.size(), 1);
        runtime->noteAudioCallback(microsecondsSince(start));
    };
    auto* callback = custom_types::MakeDelegate<UnityEngine::AudioClip::PCMReaderCallback*>(onRead);

    int const rate = runtime->sampleRate();
    auto clip = UnityEngine::AudioClip::Create("StandaloneStreamChat_Speech", rate * kClipSeconds, 1, rate, /*stream=*/true, callback);
    clip->set_hideFlags(UnityEngine::HideFlags::DontUnloadUnusedAsset);
    audioClip = clip.ptr();

    auto* source = get_gameObject()->AddComponent<UnityEngine::AudioSource*>();
    source->set_playOnAwake(false);
    source->set_loop(true);
    source->set_clip(audioClip);
    source->set_spatialBlend(0.0f);  // Non-spatial speech, positioned nowhere in the scene.
    source->set_priority(0);         // Must not be culled when a map plays many sounds.
    source->set_bypassEffects(true);
    source->set_bypassListenerEffects(true);
    source->set_bypassReverbZones(true);
    // The game may pause the listener during its pause menu. Speech follows its own pause
    // policy through SpeechService, and by default it keeps playing through that menu.
    source->set_ignoreListenerPause(true);
    source->Play();
    audioSource = source;

    INFO("Speech audio started: {} Hz mono stream, {} s loop", rate, kClipSeconds);
}

void StandaloneStreamChat::SpeechHost::Update() {
    Runtime* runtime = Runtime::get();
    if (runtime == nullptr || gHost == nullptr || gHost->failed)
        return;
    HostState& host = *gHost;

    float const frameMs = UnityEngine::Time::get_unscaledDeltaTime() * 1000.0f;
    bstts::SpeechService& service = runtime->service();
    if (runtime->settings().protectiveMode && host.monitor.onFrame(frameMs)) {
        service.setProtective(host.monitor.overloaded());
        INFO("Speech protective mode {}: {} of {} frames slow, typical {:.1f} ms", host.monitor.overloaded() ? "on" : "off",
             host.monitor.slowFrames(), bstts::LoadMonitor::kMaxWindowFrames, host.monitor.typicalMs());
    }

    if (host.audioStarted) {
        applyAudioGate(host, audioSource, *runtime);
        host.musicDucker.update(host.speaking, static_cast<float>(runtime->settings().duckMusicPercent) / 100.0f, frameMs);
    }
    if (host.bar.isGrabbing())
        host.bar.followGrab(frameMs / 1000.0f);

    host.uiElapsedMs += frameMs;
    if (host.uiElapsedMs < kUiPollMs)
        return;
    host.uiElapsedMs = 0.0f;

    // Setup happens here because the voice loads on the worker thread, and because a Unity
    // exception needs catching on this thread. It only ever runs in a menu.
    if (!host.audioStarted || !host.barCreated) {
        if (!service.isEngineReady()) {
            if (service.isEngineDisabled()) {
                ERROR("Voice failed to load. Speech is off until the game restarts.");
                host.failed = true;
            }
            return;
        }
        try {
            runtime->noteMainThread();
            if (!host.audioStarted) {
                startAudio();
                host.musicDucker.find(FindGameMixer());
                host.audioStarted = true;
            }
            if (!host.barCreated) {
                host.bar.create(service, runtime->settings());
                host.barCreated = true;
            }
        } catch (std::exception const& error) {
            // A binding that does not resolve must not take the game down with it.
            ERROR("Speech setup failed, TTS is off for this session: {}", error.what());
            service.disableSpeech();
            host.failed = true;
            return;
        }
    }

    bstts::TimeMs const now = bstts::monotonicMs();
    host.bar.setMovable(!service.isInSong());
    // The pointers are gone during play, so the quick settings could not be closed there.
    if (service.isInSong() && !service.isGamePaused())
        host.bar.showQuickSettings(false);
    bstts::Indicator const indicator = service.pollIndicator(now);
    host.speaking = indicator == bstts::Indicator::Speaking;
    host.bar.refresh(indicator, service.isUserPaused(), service.isMuted(), service.canSkip());
}

void StandaloneStreamChat::SpeechHost::OnApplicationPause(bool paused) {
    Runtime* runtime = Runtime::get();
    if (runtime == nullptr)
        return;
    if (paused)
        runtime->service().onApplicationSuspended();
    INFO("Application {}", paused ? "suspended" : "resumed");
}
