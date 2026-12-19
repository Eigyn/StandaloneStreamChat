#include "Speech/Speech.hpp"

#include <atomic>
#include <exception>
#include <string>
#include <utility>

#include "Config.hpp"
#include "GlobalNamespace/AudioTimeSyncController.hpp"
#include "GlobalNamespace/BombCutSoundEffect.hpp"
#include "GlobalNamespace/GamePause.hpp"
#include "GlobalNamespace/NoteCutSoundEffect.hpp"
#include "GlobalNamespace/Saber.hpp"
#include "UnityEngine/AudioClip.hpp"
#include "UnityEngine/AudioSource.hpp"
#include "Speech/ControlBar.hpp"
#include "Speech/Runtime.hpp"
#include "Speech/SpeechHost.hpp"
#include "UnityEngine/Application.hpp"
#ifdef SSC_BS_1_40
#include "beatsaber-hook/shared/utils/hooking.hpp"
#else
#include "beatsaber-hook/shared/hooking.hpp"
#endif
#include "logging.hpp"

// Speech follows the game through these hooks. They run on lifecycle events and only flip flags
// on the speech service, except the two that duck note sounds.

using StandaloneStreamChat::Speech::Runtime;

MAKE_HOOK_MATCH(GamePause_Pause, &GlobalNamespace::GamePause::Pause, void, GlobalNamespace::GamePause* self) {
    GamePause_Pause(self);
    if (Runtime* runtime = Runtime::get())
        runtime->service().setGamePaused(true);
}

MAKE_HOOK_MATCH(GamePause_Resume, &GlobalNamespace::GamePause::Resume, void, GlobalNamespace::GamePause* self) {
    GamePause_Resume(self);
    if (Runtime* runtime = Runtime::get())
        runtime->service().setGamePaused(false);
}

MAKE_HOOK_MATCH(AudioTimeSync_Start, &GlobalNamespace::AudioTimeSyncController::Start, void, GlobalNamespace::AudioTimeSyncController* self) {
    AudioTimeSync_Start(self);
    if (Runtime* runtime = Runtime::get()) {
        runtime->service().setGamePaused(false);
        runtime->service().setInSong(true);
    }
}

// The only signal for every way out of a song. Quitting from the pause menu never calls
// GamePause.Resume, and it returns to level select rather than the main menu, so without
// this the "game paused" hold would stay set and silence speech until the next song.
MAKE_HOOK_MATCH(AudioTimeSync_OnDestroy, &GlobalNamespace::AudioTimeSyncController::OnDestroy, void, GlobalNamespace::AudioTimeSyncController* self) {
    AudioTimeSync_OnDestroy(self);
    if (Runtime* runtime = Runtime::get()) {
        runtime->service().setGamePaused(false);
        runtime->service().setInSong(false);
    }
}

// Ducks note sounds. The mixer's sound effect level didn't reach them, so this scales each
// playing sound, every frame, to follow the duck as it comes and goes. The game sets a hit
// sound's volume from its multiplier here (a missed note is a hit sound that was never cut).
// A bad cut ignores the multiplier and keeps the volume it was given, so it is set again.
MAKE_HOOK_MATCH(NoteCutSoundEffect_OnLateUpdate, &GlobalNamespace::NoteCutSoundEffect::OnLateUpdate, void,
                GlobalNamespace::NoteCutSoundEffect* self) {
    float const gain = StandaloneStreamChat::Speech::DuckGain();
    if (gain >= 1.0f) {
        NoteCutSoundEffect_OnLateUpdate(self);
        return;
    }
    float const multiplier = self->_volumeMultiplier;
    self->_volumeMultiplier = multiplier * gain;
    NoteCutSoundEffect_OnLateUpdate(self);
    self->_volumeMultiplier = multiplier;
    if (self->_noteWasCut && !self->_goodCut && self->_audioSource)
        self->_audioSource->set_volume(self->_badCutVolume * gain);
}

// shortcut: a bomb keeps the duck it started with, follow it per frame if that is ever heard.
MAKE_HOOK_MATCH(BombCutSoundEffect_Init, &GlobalNamespace::BombCutSoundEffect::Init, void, GlobalNamespace::BombCutSoundEffect* self,
                UnityEngine::AudioClip* audioClip, GlobalNamespace::Saber* saber, float volume) {
    BombCutSoundEffect_Init(self, audioClip, saber, volume * StandaloneStreamChat::Speech::DuckGain());
}

namespace StandaloneStreamChat::Speech {
    namespace {
        // A direct file copy bypasses the qmod's version check.
#ifdef SSC_BS_1_40
        constexpr char const* kTargetGameVersion = "1.40.8_7379";
#else
        constexpr char const* kTargetGameVersion = "1.45.3_30054";
#endif

        bool setupAttempted = false;  // main thread
        // Read by the chat threads: on while TTS is enabled and the runtime exists.
        std::atomic<bool> accepting = false;
        std::atomic<std::uint64_t> localIds = 0;

        void SetUp() {
            if (setupAttempted)
                return;
            setupAttempted = true;
            try {
                auto const version = static_cast<std::string>(UnityEngine::Application::get_version());
                if (version != kTargetGameVersion) {
                    ERROR("Game version {} is not the supported {}. TTS stays off.", version, kTargetGameVersion);
                    return;
                }
                Runtime::create();
                StandaloneStreamChat::SpeechHost::create();
            } catch (std::exception const& error) {
                Runtime::shutdown();
                ERROR("Speech setup failed, TTS is off for this session: {}", error.what());
            }
        }

        bool ToPlatform(Chat::ChatPlatform platform, bstts::Platform& out) {
            switch (platform) {
                case Chat::ChatPlatform::Twitch:
                    out = bstts::Platform::Twitch;
                    return true;
                case Chat::ChatPlatform::YouTube:
                    out = bstts::Platform::YouTube;
                    return true;
                case Chat::ChatPlatform::Kick:
                    out = bstts::Platform::Kick;
                    return true;
                case Chat::ChatPlatform::System:
                    break;
            }
            return false;
        }

        void ShowBar() {
            auto const& settings = GetConfig().speech;
            if (auto* bar = ControlBar::instance())
                bar->setVisible(settings.enabled && settings.showBar);
            // Only the bar can end a pause or mute, so neither may outlast it.
            if (Runtime* runtime = Runtime::get(); runtime != nullptr && !settings.showBar) {
                runtime->service().setUserPaused(false);
                runtime->service().setMuted(false);
            }
        }

        // Moderation events name a user by ID where the platform gives one, else by login.
        std::string const& AuthorIdOf(Chat::ChatMessage const& message) {
            if (!message.userId.empty())
                return message.userId;
            if (!message.authorLogin.empty())
                return message.authorLogin;
            return message.author;
        }
    }

    void Init() {
        // A named logger: beatsaber-hook 6 (1.40.8) takes it by non-const reference.
        static auto hookLogger = Paper::ConstLoggerContext(MOD_ID);
        INSTALL_HOOK(hookLogger, GamePause_Pause);
        INSTALL_HOOK(hookLogger, GamePause_Resume);
        INSTALL_HOOK(hookLogger, AudioTimeSync_Start);
        INSTALL_HOOK(hookLogger, AudioTimeSync_OnDestroy);
        INSTALL_HOOK(hookLogger, NoteCutSoundEffect_OnLateUpdate);
        INSTALL_HOOK(hookLogger, BombCutSoundEffect_Init);
    }

    void Shutdown() {
        accepting.store(false, std::memory_order_relaxed);
        setupAttempted = true;
        Runtime::shutdown();
    }

    void MainMenuActivated() {
        if (GetConfig().speech.enabled && !setupAttempted)
            SetEnabled(true);
        if (Runtime* runtime = Runtime::get()) {
            runtime->service().setInSong(false);
            runtime->service().setGamePaused(false);
        }
    }

    void SetEnabled(bool enabled) {
        if (enabled)
            SetUp();
        Runtime* runtime = Runtime::get();
        accepting = enabled && runtime != nullptr;
        if (runtime != nullptr)
            runtime->service().setOff(!enabled);  // off also stops what is being said
        ShowBar();
        INFO("TTS {}", enabled ? "on" : "off");
    }

    void ApplySettings() {
        if (Runtime* runtime = Runtime::get())
            runtime->applySettings();
        ShowBar();
    }

    void TestSpeech() {
        if (Runtime* runtime = Runtime::get(); runtime != nullptr && accepting) {
            runtime->service().skip();  // so the sample is heard now, in the voice just picked
            runtime->service().speakTest("This is how chat messages will sound.");
        }
    }

    void ResetBarPosition() {
        if (auto* bar = ControlBar::instance())
            bar->resetPosition();
    }

    void OnChat(Chat::ChatMessage const& message, int generation) {
        if (!accepting.load(std::memory_order_relaxed))
            return;
        bstts::Platform platform;
        if (!ToPlatform(message.platform, platform))
            return;
        Runtime* runtime = Runtime::get();
        if (runtime == nullptr)
            return;
        bstts::SpeechService& service = runtime->service();
        auto const session = static_cast<std::uint32_t>(generation);
        service.setSessionGeneration(platform, session);
        bstts::TimeMs const now = bstts::monotonicMs();

        // One connection per platform, so the platform alone identifies the channel. That keeps
        // the speech keys stable on platforms whose moderation events carry no channel ID.
        switch (message.event) {
            case Chat::ChatEvent::Message: {
                if (message.isNotice || message.isDeleted)
                    return;
                bstts::ChatMessage chat;
                chat.platform = platform;
                // An empty ID would make every later message look like a duplicate of the first.
                chat.messageId = !message.messageId.empty() ? message.messageId : "local-" + std::to_string(++localIds);
                chat.authorId = AuthorIdOf(message);
                chat.displayName = message.author;
                if (message.segments.empty()) {
                    chat.rawText = message.text;
                } else {
                    // Emotes are marked so they are left out of the speech rather than read by name.
                    // A Super Chat leads with the amount: left out before a command, so "!tts" is seen.
                    bool skipAmount = message.platform == Chat::ChatPlatform::YouTube && message.isHighlighted &&
                        message.text.starts_with('!');
                    for (auto const& segment : message.segments) {
                        if (std::exchange(skipAmount, false))
                            continue;
                        auto const begin = static_cast<std::uint32_t>(chat.rawText.size());
                        chat.rawText += segment.text;
                        if (segment.IsEmote())
                            chat.emoteSpans.push_back({begin, static_cast<std::uint32_t>(chat.rawText.size())});
                    }
                }
                chat.receiptTimeMs = now;
                chat.sessionGeneration = session;
                service.submit(std::move(chat));
                return;
            }
            case Chat::ChatEvent::RemoveMessage:
                if (!message.messageId.empty())
                    service.submitClear({platform, bstts::ClearKind::Message, {}, message.messageId, now});
                return;
            case Chat::ChatEvent::RemoveUser:
                // Speech knows users by ID. A Twitch clear naming only a login can't be matched, so
                // drop all of Twitch's waiting speech rather than read what was removed.
                if (message.userId.empty() && message.platform == Chat::ChatPlatform::Twitch)
                    service.submitClear({platform, bstts::ClearKind::Channel, {}, {}, now});
                else
                    service.submitClear({platform, bstts::ClearKind::User, {}, AuthorIdOf(message), now});
                return;
            case Chat::ChatEvent::ClearChannel:
                service.submitClear({platform, bstts::ClearKind::Channel, {}, {}, now});
                return;
            case Chat::ChatEvent::ChannelIdentity:
                return;
        }
    }

    void PlatformRetired(Chat::ChatPlatform chatPlatform, int generation) {
        bstts::Platform platform;
        Runtime* runtime = Runtime::get();
        if (runtime != nullptr && ToPlatform(chatPlatform, platform))
            runtime->service().setSessionGeneration(platform, static_cast<std::uint32_t>(generation));
    }
}

