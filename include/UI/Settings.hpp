#pragma once

#include "UnityEngine/Component.hpp"

#include <string_view>

namespace StandaloneStreamChat::UI {
    /// Builds one settings screen from `bsml` on `view`, with a SettingsHost
    /// as its binding target. Once per view.
    void BuildSettingsView(UnityEngine::Component* view, std::string_view bsml);
}
