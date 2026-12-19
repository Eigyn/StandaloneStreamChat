#include "bstts/text_normalizer.hpp"

#include <algorithm>
#include <array>

namespace bstts {
namespace {

struct Decoded {
  char32_t codepoint = 0;
  std::size_t length = 1;
  bool valid = false;
};

// Strict decoder: rejects truncated sequences, overlong forms, surrogates and values
// beyond U+10FFFF. An invalid lead byte consumes one byte, so progress is guaranteed.
Decoded decodeUtf8(std::string_view text, std::size_t at) noexcept {
  Decoded out;
  const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(text[i]); };
  const unsigned char lead = byte(at);
  if (lead < 0x80) {
    out.codepoint = lead;
    out.valid = true;
    return out;
  }
  std::size_t extra = 0;
  char32_t cp = 0;
  char32_t minimum = 0;
  if ((lead & 0xE0) == 0xC0) {
    extra = 1;
    cp = lead & 0x1F;
    minimum = 0x80;
  } else if ((lead & 0xF0) == 0xE0) {
    extra = 2;
    cp = lead & 0x0F;
    minimum = 0x800;
  } else if ((lead & 0xF8) == 0xF0) {
    extra = 3;
    cp = lead & 0x07;
    minimum = 0x10000;
  } else {
    return out;
  }
  if (at + extra >= text.size()) return out;  // Truncated sequence.
  for (std::size_t i = 1; i <= extra; ++i) {
    const unsigned char next = byte(at + i);
    if ((next & 0xC0) != 0x80) return out;
    cp = (cp << 6) | (next & 0x3F);
  }
  if (cp < minimum || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return out;
  out.codepoint = cp;
  out.length = extra + 1;
  out.valid = true;
  return out;
}

void appendUtf8(std::string& out, char32_t cp) {
  if (cp < 0x80) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

bool isRemovedInvisible(char32_t cp) noexcept {
  return (cp < 0x20) || (cp >= 0x7F && cp <= 0x9F) || cp == 0xAD ||  // Controls, soft hyphen.
         (cp >= 0x200B && cp <= 0x200F) ||                           // Zero width, direction marks.
         (cp >= 0x202A && cp <= 0x202E) ||                           // Bidi embedding/override.
         (cp >= 0x2060 && cp <= 0x206F) ||                           // Word joiner, invisible ops.
         cp == 0xFEFF ||                                             // BOM.
         (cp >= 0xFE00 && cp <= 0xFE0F) ||                           // Variation selectors.
         (cp >= 0xE0000 && cp <= 0xE0FFF) ||                         // Tags, used to defeat
                                                                     // duplicate-message checks.
         (cp >= 0x0300 && cp <= 0x036F) ||                           // Combining marks ("zalgo").
         (cp >= 0x1AB0 && cp <= 0x1AFF) || (cp >= 0x1DC0 && cp <= 0x1DFF) ||
         (cp >= 0x20D0 && cp <= 0x20FF) || (cp >= 0xFE20 && cp <= 0xFE2F);
}

bool isSpaceLike(char32_t cp) noexcept {
  return cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == 0xA0 || cp == 0x1680 ||
         (cp >= 0x2000 && cp <= 0x200A) || cp == 0x2028 || cp == 0x2029 || cp == 0x202F ||
         cp == 0x205F || cp == 0x3000;
}

char32_t asciiLowerCp(char32_t cp) noexcept { return cp >= 'A' && cp <= 'Z' ? cp + 32 : cp; }

bool isAsciiDigit(char32_t cp) noexcept { return cp >= '0' && cp <= '9'; }

bool isAsciiAlnum(unsigned char c) noexcept {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool startsWith(std::string_view text, std::string_view prefix) noexcept {
  return text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix;
}

// Conservative: only explicit schemes, "www." and well-known link suffixes count, so
// that ordinary punctuation such as "e.g." or "wait.what" stays in the message.
bool looksLikeUrl(std::string_view token) {
  std::string lower = asciiLower(token);
  while (!lower.empty() && std::string_view(".,;:!?)]}'\"").find(lower.back()) != std::string_view::npos) {
    lower.pop_back();
  }
  if (lower.find("://") != std::string::npos || startsWith(lower, "www.")) return true;

  const std::size_t slash = lower.find('/');
  const std::string_view host = std::string_view(lower).substr(0, slash);
  const std::size_t dot = host.rfind('.');
  if (dot == std::string_view::npos || dot == 0) return false;
  const std::string_view tld = host.substr(dot + 1);
  static constexpr std::array<std::string_view, 16> kLinkSuffixes = {
      "com", "net", "org", "tv", "gg", "io", "be", "ly", "co", "me", "app", "dev", "xyz", "info",
      "uk", "ru"};
  return std::find(kLinkSuffixes.begin(), kLinkSuffixes.end(), tld) != kLinkSuffixes.end();
}

// Single-letter folds for U+0100..U+017F.
constexpr std::string_view kLatinExtendedA =
    "AaAaAa"          // 0100
    "CcCcCcCc"        // 0106
    "DdDd"            // 010E
    "EeEeEeEeEe"      // 0112
    "GgGgGgGg"        // 011C
    "HhHh"            // 0124
    "IiIiIiIiIi"      // 0128
    "Ii"              // 0132
    "Jj"              // 0134
    "Kkk"             // 0136
    "LlLlLlLlLl"      // 0139
    "NnNnNnnNn"       // 0143
    "OoOoOo"          // 014C
    "Oo"              // 0152
    "RrRrRr"          // 0154
    "SsSsSsSs"        // 015A
    "TtTtTt"          // 0162
    "UuUuUuUuUuUu"    // 0168
    "Ww"              // 0174
    "YyY"             // 0176
    "ZzZzZz"          // 0179
    "s";              // 017F
static_assert(kLatinExtendedA.size() == 0x80);

// Returns the ASCII spelling of a code point, or an empty view if it has none.
std::string_view foldCodepoint(char32_t cp) noexcept {
  static constexpr std::string_view kLatin1[] = {
      "A", "A", "A", "A", "A", "A", "AE", "C", "E", "E", "E",  "E", "I", "I", "I", "I",  // 00C0
      "D", "N", "O", "O", "O", "O", "O",  "",  "O", "U", "U",  "U", "U", "Y", "Th", "ss",  // 00D0
      "a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e",  "e", "i", "i", "i", "i",  // 00E0
      "d", "n", "o", "o", "o", "o", "o",  "",  "o", "u", "u",  "u", "u", "y", "th", "y"};  // 00F0
  if (cp >= 0xC0 && cp <= 0xFF) return kLatin1[cp - 0xC0];
  if (cp >= 0x100 && cp <= 0x17F) return kLatinExtendedA.substr(cp - 0x100, 1);
  return {};
}

}  // namespace

std::string asciiLower(std::string_view text) {
  std::string out(text);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  }
  return out;
}

std::size_t countCodepoints(std::string_view text) noexcept {
  std::size_t count = 0;
  for (const char c : text) {
    if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++count;
  }
  return count;
}

std::string cleanChatText(std::string_view raw, const std::vector<ByteSpan>& emoteSpans,
                          const CleanupOptions& options) {
  const std::string_view input = raw.substr(0, std::min(raw.size(), options.maxRawBytes));

  // First pass: code points. Whitespace is normalized to single ASCII spaces here,
  // which lets the second pass split on ' ' alone.
  std::string text;
  text.reserve(input.size());
  char32_t previous = 0;
  std::size_t run = 0;
  std::size_t digitRun = 0;
  const auto emit = [&](char32_t cp) {
    if (isSpaceLike(cp)) {
      if (previous != ' ') text.push_back(' ');
      previous = ' ';
      run = 0;
      digitRun = 0;
      return;
    }
    if (isAsciiDigit(cp)) {
      // Digits are capped by total run length, because "1000000" is not repetition.
      if (++digitRun > options.maxDigitRun) return;
      previous = cp;
      run = 0;
      appendUtf8(text, cp);
      return;
    }
    digitRun = 0;
    const char32_t folded = asciiLowerCp(cp);
    if (folded == previous) {
      if (++run >= options.maxRepeatedChars) return;
    } else {
      previous = folded;
      run = 0;
    }
    appendUtf8(text, cp);
  };

  std::size_t at = 0;
  while (at < input.size()) {
    bool insideEmote = false;
    for (const ByteSpan& span : emoteSpans) {
      if (at >= span.begin && at < span.end) {
        at = std::min<std::size_t>(span.end, input.size());
        insideEmote = true;
        break;
      }
    }
    if (insideEmote) {
      emit(' ');
      continue;
    }

    const Decoded decoded = decodeUtf8(input, at);
    at += decoded.length;
    if (!decoded.valid) continue;

    const char32_t cp = decoded.codepoint;
    if (isSpaceLike(cp)) {
      emit(' ');
    } else if (isRemovedInvisible(cp)) {
      continue;
    } else if (cp == 0x2018 || cp == 0x2019 || cp == 0x201A || cp == 0x201B || cp == 0x2032) {
      emit('\'');
    } else if (cp == 0x201C || cp == 0x201D || cp == 0x201E || cp == 0x201F || cp == 0x2033) {
      emit('"');
    } else if (cp >= 0x2010 && cp <= 0x2015) {
      emit('-');
    } else if (cp == 0x2026) {
      emit('.');
      emit('.');
      emit('.');
    } else if (cp >= 0xFF01 && cp <= 0xFF5E) {
      emit(cp - 0xFEE0);  // Fullwidth forms, often used to evade word filters.
    } else {
      emit(cp);
    }
  }

  // Second pass: tokens. Removes URLs and repeated words.
  std::string out;
  out.reserve(text.size());
  std::string previousToken;
  std::size_t tokenRun = 0;
  std::size_t begin = 0;
  while (begin <= text.size()) {
    std::size_t end = text.find(' ', begin);
    if (end == std::string::npos) end = text.size();
    const std::string_view token = std::string_view(text).substr(begin, end - begin);
    begin = end + 1;
    if (token.empty() || looksLikeUrl(token)) continue;

    std::string lower = asciiLower(token);
    if (lower == previousToken) {
      if (++tokenRun >= options.maxRepeatedWords) continue;
    } else {
      previousToken = std::move(lower);
      tokenRun = 0;
    }
    if (!out.empty()) out.push_back(' ');
    out.append(token);
  }
  return out;
}

std::string foldToSpeechAscii(std::string_view cleaned) {
  std::string out;
  out.reserve(cleaned.size());
  std::size_t at = 0;
  const auto pushSpace = [&] {
    if (!out.empty() && out.back() != ' ') out.push_back(' ');
  };
  while (at < cleaned.size()) {
    const Decoded decoded = decodeUtf8(cleaned, at);
    at += decoded.length;
    if (!decoded.valid) continue;
    const char32_t cp = decoded.codepoint;
    if (cp == ' ') {
      pushSpace();
    } else if (cp > 0x20 && cp < 0x7F) {
      out.push_back(static_cast<char>(cp));
    } else if (const std::string_view folded = foldCodepoint(cp); !folded.empty()) {
      out.append(folded);
    } else {
      pushSpace();  // Keeps neighboring words apart, as in "hello你world".
    }
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

bool hasSpeakableContent(std::string_view text) noexcept {
  return std::any_of(text.begin(), text.end(),
                     [](char c) { return isAsciiAlnum(static_cast<unsigned char>(c)); });
}

std::string truncateAtWordBoundary(std::string_view text, std::size_t maxChars) {
  std::size_t chars = 0;
  std::size_t at = 0;
  std::size_t lastSpace = std::string_view::npos;
  while (at < text.size() && chars < maxChars) {
    const Decoded decoded = decodeUtf8(text, at);
    if (decoded.valid && decoded.codepoint == ' ') lastSpace = at;
    at += decoded.length;
    ++chars;
  }
  if (at >= text.size()) return std::string(text);
  // If the cut already lands on a boundary, the current word fits completely.
  if (text[at] == ' ') return std::string(text.substr(0, at));
  // No space at all: a single enormous token gets a hard cut rather than vanishing.
  if (lastSpace == std::string_view::npos || lastSpace == 0) return std::string(text.substr(0, at));
  return std::string(text.substr(0, lastSpace));
}

std::string speakableDisplayName(std::string_view name, std::size_t maxChars) {
  std::string folded = foldToSpeechAscii(cleanChatText(name, {}));
  for (char& c : folded) {
    if (!isAsciiAlnum(static_cast<unsigned char>(c)) && c != '\'') c = ' ';
  }
  std::string out;
  out.reserve(folded.size());
  for (const char c : folded) {
    if (c == ' ' && (out.empty() || out.back() == ' ')) continue;
    out.push_back(c);
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return hasSpeakableContent(out) ? truncateAtWordBoundary(out, maxChars) : std::string();
}

}  // namespace bstts
