#pragma once

#include "Chat/ChatMessage.hpp"

// Reads chat aloud on the headset with Flite (ported from BSTTS). The rest of the mod talks
// to it only through these calls. Nothing is loaded until TTS is on and the main menu is up,
// so with TTS off it costs only the hooks and a flag check per chat message.
namespace StandaloneStreamChat::Speech {
    /// late_load: installs the song and pause hooks.
    void Init();
    /// Main thread, on every main menu activation. Starts speech the first time, if enabled.
    void MainMenuActivated();
    /// Main thread, at mod unload. Stops and joins every speech thread. No Unity calls.
    /// Safe if speech never started.
    void Shutdown();
    /// Main thread, from the settings screen. Starts or silences speech and shows or hides the bar.
    void SetEnabled(bool enabled);
    /// Main thread. Applies GetConfig().speech to running speech and the bar.
    void ApplySettings();
    void TestSpeech();
    void ResetBarPosition();

    /// Chat threads. `generation` is the ChatManager generation of the service that sent it.
    void OnChat(Chat::ChatMessage const& message, int generation);
    /// Main thread. Drops queued speech from a platform's previous connection.
    void PlatformRetired(Chat::ChatPlatform platform, int generation);
}
