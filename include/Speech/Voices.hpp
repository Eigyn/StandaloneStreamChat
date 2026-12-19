#pragma once

#include <array>

namespace StandaloneStreamChat::Speech {

    struct VoiceInfo {
        char const* id;      // the Flite voice
        char const* label;   // list text
        char const* impact;  // list subtext
        // Make-up gain to about -15 dBFS of speech, from the RMS of BSTTS's benchmark output.
        float gain;
    };

    // In settings order: Settings::voice is an index into this. Costs are from BSTTS's Quest 3
    // benchmark (docs/M0-RESULTS.md there): CPU of one core per second of speech, and peak memory
    // on chat text, then on long, symbol-heavy hostile text. All three are 16 kHz.
    inline constexpr std::array<VoiceInfo, 3> kVoices{{
        {"cmu_us_kal16", "Kal - male, robotic", "Light: 0.1% CPU, 9-11 MB", 4.5f},
        {"cmu_us_slt", "SLT - female, natural", "Heavy: 1.7% CPU, 17-36 MB", 1.0f},
        {"cmu_us_rms", "RMS - male, natural", "Heavy: 1.6% CPU, 18-41 MB", 2.0f},
    }};

}  // namespace StandaloneStreamChat::Speech
