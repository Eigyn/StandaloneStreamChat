#pragma once

#include "Chat/ChatMessage.hpp"

#include <string>
#include <string_view>
#include <vector>

// The Filters tab. Set on the main thread, checked on the chat threads.
namespace StandaloneStreamChat::Chat {
    enum class FilterResult {
        Show,
        HideCommand,  // by Hide Commands alone: out of the feed; requests and speech still see it
        Hide,         // off an Allowlist: out of the feed and not read aloud; requests still see it
        Block,        // on a Blocklist: dropped, requests and speech included
    };

    /// A Blocklist hides what's on it; an Allowlist shows only what's on it,
    /// and lets everything through while it's empty.
    struct FilterList {
        std::vector<std::string> entries;  // from NormalizeFilterEntry
        bool allow = false;
    };

    /// "  @Spam Bot " -> "spam bot": trimmed, lowercased, a leading '@' dropped.
    /// Word entries keep their leading '@' but cannot consist of it alone.
    std::string NormalizeFilterEntry(std::string_view text, bool word = false);

    /// Case-insensitive phrase matching. Letters, digits and combining marks
    /// form words, and pairs of regional indicators stay together.
    bool ContainsPhrase(std::string_view text, std::string_view phrase);

    void SetFilters(FilterList users, FilterList words, bool hideCommands);

    /// What the filters do with a viewer's message. Users match the display
    /// name or login; words match the text.
    FilterResult CheckFilters(ChatMessage const& message);
}
