#pragma once

#include "UnityEngine/AudioClip.hpp"
#include "UnityEngine/AudioSource.hpp"
#include "UnityEngine/MonoBehaviour.hpp"
#include "custom-types/shared/macros.hpp"

// The one persistent Unity object for speech. It holds the audio source and runs a small
// per-frame check. Created once in a menu and carried across scene changes.
//
// This class lives in garbage-collected il2cpp memory, so it only has fields the collector
// knows about. Ordinary C++ state is kept in a separate heap object in the .cpp file.
DECLARE_CLASS_CODEGEN(StandaloneStreamChat, SpeechHost, UnityEngine::MonoBehaviour) {
    // The clip in turn keeps the PCM callback delegate alive, and that delegate has to
    // outlive every audio callback.
    DECLARE_INSTANCE_FIELD(UnityEngine::AudioSource*, audioSource);
    DECLARE_INSTANCE_FIELD(UnityEngine::AudioClip*, audioClip);

    DECLARE_INSTANCE_METHOD(void, Update);
    DECLARE_INSTANCE_METHOD(void, OnApplicationPause, bool paused);

    DECLARE_DEFAULT_CTOR();

   public:
    static StandaloneStreamChat::SpeechHost* create();

   private:
    void startAudio();
};

namespace StandaloneStreamChat::Speech {
    /// Main thread. How loud game audio is now relative to its own level while speech ducks it:
    /// 1 = not ducked. Hit sounds take it per note, since the mixer's effect level misses them.
    float DuckGain() noexcept;
}
