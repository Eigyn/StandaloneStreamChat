#pragma once
#include <cctype>
#include <cstdint>
#include <charconv>
#include <string>
#include <string_view>

namespace StandaloneStreamChat::Chat {
    inline uint64_t UnsignedNumber(std::string_view text) {
        uint64_t value = 0;
        auto result = std::from_chars(text.data(), text.data() + text.size(), value);
        return result.ec == std::errc{} && result.ptr == text.data() + text.size() ? value : 0;
    }

    // Twitch and Kick put the channel after a route in pop-out and dashboard links.
    inline std::string ProfileLogin(std::string_view path) {
        if (path.starts_with("popout/") || path.starts_with("u/"))
            path.remove_prefix(path.find('/') + 1);
        while (path.starts_with('@') || path.starts_with('#'))
            path.remove_prefix(1);
        return std::string(path.substr(0, path.find_first_of("/?#")));
    }

    // IRC, viewer counts and third-party resources must use the same login.
    inline std::string TwitchLogin(std::string_view input) {
        std::string login;
        for (unsigned char c : input)
            if (!std::isspace(c))
                login.push_back(static_cast<char>(std::tolower(c)));
        for (std::string_view prefix : {"https://", "http://", "www.", "m.", "dashboard.", "twitch.tv/"})
            if (login.starts_with(prefix))
                login.erase(0, prefix.size());
        return ProfileLogin(login);
    }

    inline bool ContainsMention(std::string_view text, std::string_view login) {
        if (login.starts_with('@')) login.remove_prefix(1);
        if (login.empty()) return false;
        auto word = [](unsigned char c) { return std::isalnum(c) || c == '_'; };
        for (size_t i = 0; i + login.size() < text.size(); i++) {
            if (text[i] != '@' || (i && word(text[i - 1]))) continue;
            size_t j = 0;
            while (j < login.size() && std::tolower(static_cast<unsigned char>(text[i + 1 + j])) == std::tolower(static_cast<unsigned char>(login[j]))) j++;
            if (j == login.size() && (i + 1 + j == text.size() || !word(text[i + 1 + j]))) return true;
        }
        return false;
    }
}
