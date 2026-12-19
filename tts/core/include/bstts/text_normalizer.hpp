#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "bstts/chat_message.hpp"

namespace bstts {

struct CleanupOptions {
  std::size_t maxRawBytes = 2048;     // Input past this is ignored before any other work.
  std::size_t maxRepeatedChars = 3;   // "soooooo" -> "sooo"
  std::size_t maxRepeatedWords = 3;   // "lol lol lol lol" -> "lol lol lol"
  std::size_t maxDigitRun = 12;       // Long digit runs are read digit by digit and are
                                      // the most expensive input for the speech engine.
};

// Removes emote spans, URLs and characters that interfere with speech or display,
// and collapses repetition. Malformed UTF-8 is dropped. The output is still UTF-8.
std::string cleanChatText(std::string_view raw, const std::vector<ByteSpan>& emoteSpans,
                          const CleanupOptions& options = {});

// Reduces cleaned text to the printable ASCII the bundled voice can pronounce. Accented
// Latin letters are folded ("cafe"); anything else, such as CJK or emoji, is removed.
std::string foldToSpeechAscii(std::string_view cleaned);

// True if at least one letter or digit remains. Emote-only messages fail this.
bool hasSpeakableContent(std::string_view text) noexcept;

// Keeps at most maxChars code points, cutting at a word boundary when one exists.
std::string truncateAtWordBoundary(std::string_view text, std::size_t maxChars);

// Makes a display name speakable ("Cool_Guy-99" -> "Cool Guy 99"), at most maxChars long.
// Returns an empty string if nothing pronounceable remains.
std::string speakableDisplayName(std::string_view name, std::size_t maxChars = 32);

std::string asciiLower(std::string_view text);

std::size_t countCodepoints(std::string_view text) noexcept;

}  // namespace bstts
