#include "Chat/ChatFilter.hpp"
#include "Chat/UnicodeMarks.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <locale.h>
#include <mutex>
#include <wctype.h>
#include <utf8.h>

namespace StandaloneStreamChat::Chat {
    namespace {
        std::mutex lock;
        FilterList users, words;
        bool hideCommands = false;

        std::string_view Trim(std::string_view text) {
            auto isSpace = [](unsigned char c) { return std::isspace(c) != 0; };
            while (!text.empty() && isSpace(text.front()))
                text.remove_prefix(1);
            while (!text.empty() && isSpace(text.back()))
                text.remove_suffix(1);
            return text;
        }

        std::string_view WithoutAt(std::string_view name) { return name.starts_with('@') ? Trim(name.substr(1)) : name; }

        // Leave Unity's process locale alone. Both Bionic and glibc provide C.UTF-8.
        locale_t TextLocale() {
            static locale_t locale = newlocale(LC_CTYPE_MASK, "C.UTF-8", nullptr);
            return locale;
        }

        bool IsWordChar(char32_t c) {
            auto locale = TextLocale();
            return (locale ? iswalnum_l(c, locale) : iswalnum(c)) || IsCombiningMark(c);
        }

        // Unicode Default_Ignorable_Code_Point, applied only to the comparison text.
        bool IsIgnorable(char32_t c) {
            return c == 0xad || c == 0x34f || c == 0x61c || (c >= 0x115f && c <= 0x1160) || (c >= 0x17b4 && c <= 0x17b5) ||
                   (c >= 0x180b && c <= 0x180f) || (c >= 0x200b && c <= 0x200f) || (c >= 0x202a && c <= 0x202e) ||
                   (c >= 0x2060 && c <= 0x206f) || c == 0x3164 || (c >= 0xfe00 && c <= 0xfe0f) || c == 0xfeff || c == 0xffa0 ||
                   (c >= 0xfff0 && c <= 0xfff8) || (c >= 0x1bca0 && c <= 0x1bca3) || (c >= 0x1d173 && c <= 0x1d17a) ||
                   (c >= 0xe0000 && c <= 0xe0fff);
        }

        std::u32string LowerText(std::string_view text, bool phrase) {
            std::u32string result;
            auto locale = TextLocale();
            for (auto it = text.begin(); it != text.end();) {
                char32_t c;
                try {
                    c = utf8::next(it, text.end());
                } catch (utf8::exception const&) {
                    ++it;
                    c = U'\ufffd';
                }
                if (IsIgnorable(c))
                    continue;
                // Non-breaking spaces aren't classified as whitespace by every libc.
                if (phrase && (c == 0xa0 || c == 0x2007 || c == 0x202f || (locale ? iswspace_l(c, locale) : iswspace(c)))) {
                    if (!result.empty() && result.back() != U' ')
                        result.push_back(U' ');
                } else {
                    result.push_back(locale ? towlower_l(c, locale) : towlower(c));
                }
            }
            if (phrase && !result.empty() && result.back() == U' ')
                result.pop_back();
            return result;
        }

        std::string Lower(std::string_view text) {
            auto lower = LowerText(text, false);
            std::string result;
            utf8::utf32to8(lower.begin(), lower.end(), std::back_inserter(result));
            return result;
        }

        // Regional indicators pair from the start of each run. A match may
        // touch the next flag but cannot start or end halfway through a pair.
        bool InsideFlag(std::u32string_view text, size_t boundary) {
            auto regional = [](char32_t c) { return c >= 0x1f1e6 && c <= 0x1f1ff; };
            if (boundary == 0 || boundary == text.size() || !regional(text[boundary]))
                return false;
            size_t start = boundary;
            while (start > 0 && regional(text[start - 1]))
                --start;
            return (boundary - start) % 2 != 0;
        }

        bool Matches(std::u32string_view text, std::u32string_view phrase) {
            if (phrase.empty())
                return false;
            for (auto at = text.find(phrase); at != text.npos; at = text.find(phrase, at + 1)) {
                auto end = at + phrase.size();
                bool startFree = at == 0 || !IsWordChar(phrase.front()) || !IsWordChar(text[at - 1]);
                bool endFree = end == text.size() || !IsWordChar(phrase.back()) || !IsWordChar(text[end]);
                if (startFree && endFree && !InsideFlag(text, at) && !InsideFlag(text, end))
                    return true;
            }
            return false;
        }

        bool Listed(FilterList const& list, auto matches) { return std::any_of(list.entries.begin(), list.entries.end(), matches); }
    }

    std::string NormalizeFilterEntry(std::string_view text, bool word) {
        text = Trim(text);
        auto entry = Lower(word ? text : WithoutAt(text));
        if (word && Trim(entry) == "@")
            return {};
        return entry;
    }

    bool ContainsPhrase(std::string_view text, std::string_view phrase) {
        return Matches(LowerText(text, true), LowerText(phrase, true));
    }

    void SetFilters(FilterList newUsers, FilterList newWords, bool hide) {
        std::lock_guard guard(lock);
        users = std::move(newUsers);
        words = std::move(newWords);
        hideCommands = hide;
    }

    FilterResult CheckFilters(ChatMessage const& message) {
        std::lock_guard guard(lock);
        bool userListed = false;
        if (!users.entries.empty()) {
            // YouTube names can carry an '@', which the entries drop.
            auto author = Lower(WithoutAt(message.author));
            auto login = Lower(message.authorLogin);
            userListed = Listed(users, [&](auto const& user) { return user == author || user == login; });
        }
        bool wordListed = false;
        if (!words.entries.empty()) {
            auto text = LowerText(message.text, true);
            wordListed = Listed(words, [&](auto const& word) { return Matches(text, LowerText(word, true)); });
        }
        if ((userListed && !users.allow) || (wordListed && !words.allow))
            return FilterResult::Block;
        if ((users.allow && !users.entries.empty() && !userListed) || (words.allow && !words.entries.empty() && !wordListed))
            return FilterResult::Hide;
        // A Super Chat's amount is in the display runs, outside the command text.
        bool superChat = message.platform == ChatPlatform::YouTube && message.isHighlighted;
        if (hideCommands && !message.isNotice && !superChat && Trim(message.text).starts_with('!'))
            return FilterResult::HideCommand;
        return FilterResult::Show;
    }
}
