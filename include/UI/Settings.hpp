#pragma once

#include "UnityEngine/Component.hpp"

#include <string_view>

namespace StandaloneStreamChat::UI {
    /// Builds one settings screen from `bsml` on `view`, with a SettingsHost
    /// as its binding target. Once per view.
    void BuildSettingsView(UnityEngine::Component* view, std::string_view bsml);
    /// Outlines every window (a tag with a `bg`) on a parsed view. Once per view.
    void AddWindowBorders(UnityEngine::Component* view);
}
