#include <random>
#include <string>

#include "bstts/text_normalizer.hpp"
#include "test_harness.hpp"

using namespace bstts;

namespace {
std::string clean(std::string_view text) { return cleanChatText(text, {}); }

bool isPrintableAscii(const std::string& text) {
  for (const char c : text) {
    if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7E) return false;
  }
  return true;
}

// A strict check, written separately from the decoder under test.
bool isValidUtf8(const std::string& s) {
  std::size_t i = 0;
  while (i < s.size()) {
    const auto c = static_cast<unsigned char>(s[i]);
    std::size_t extra = c < 0x80 ? 0 : (c >> 5) == 0x6 ? 1 : (c >> 4) == 0xE ? 2 : (c >> 3) == 0x1E ? 3 : 99;
    if (extra == 99 || i + extra >= s.size() + (extra == 0 ? 1 : 0)) return false;
    for (std::size_t k = 1; k <= extra; ++k) {
      if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
    }
    i += extra + 1;
  }
  return true;
}
}  // namespace

TEST(text_removes_invisible_and_control_characters) {
  CHECK_EQ(clean("he\xE2\x80\x8Bllo\x07 wor\xE2\x80\xAEld"), "hello world");
  // Chat clients append this tag character to get around duplicate-message checks.
  CHECK_EQ(clean("hi \xF3\xA0\x80\x80"), "hi");
  // Combining marks, as used for "zalgo" text.
  CHECK_EQ(clean("a\xCC\x81\xCC\x82\xCC\x83"), "a");
}

TEST(text_survives_malformed_utf8) {
  CHECK_EQ(clean("ok\xFF \xC0\xAF"), "ok");           // Invalid byte and overlong form.
  CHECK_EQ(clean("a\xED\xA0\x80z"), "az");            // Encoded surrogate.
  CHECK_EQ(clean("end\xE2\x82"), "end");              // Truncated sequence at the end.
  CHECK_EQ(clean("end\xF0\x9F"), "end");
  CHECK_EQ(clean("\xF4\x90\x80\x80x"), "x");          // Beyond U+10FFFF.
  CHECK_EQ(clean(""), "");
}

TEST(text_normalizes_whitespace_and_typography) {
  CHECK_EQ(clean("  a\t\tb\n\nc\xC2\xA0\xC2\xA0" "d  "), "a b c d");
  CHECK_EQ(clean("it\xE2\x80\x99s"), "it's");
  CHECK_EQ(clean("wait\xE2\x80\xA6"), "wait...");
  // Fullwidth letters are a common way of evading word filters.
  CHECK_EQ(clean("\xEF\xBD\x88\xEF\xBD\x89"), "hi");
}

TEST(text_removes_urls_but_keeps_ordinary_dotted_words) {
  CHECK_EQ(clean("see https://a.example/x now"), "see now");
  CHECK_EQ(clean("go www.example.test ok"), "go ok");
  CHECK_EQ(clean("join discord.gg/abc123 please"), "join please");
  CHECK_EQ(clean("watch youtu.be/xyz, then"), "watch then");
  CHECK_EQ(clean("HTTP://LOUD.EXAMPLE/A hi"), "hi");
  CHECK_EQ(clean("e.g. wait.what v1.2 3.14"), "e.g. wait.what v1.2 3.14");
}

TEST(text_collapses_repetition) {
  CHECK_EQ(clean("sooooooo"), "sooo");
  CHECK_EQ(clean("!!!!!!!!"), "!!!");
  CHECK_EQ(clean("AaAaAaAa"), "AaA");
  CHECK_EQ(clean("lol lol lol lol lol"), "lol lol lol");
  CHECK_EQ(clean("LOL lol LoL lol ok"), "LOL lol LoL ok");
}

TEST(text_keeps_numbers_but_caps_digit_runs) {
  CHECK_EQ(clean("1000000"), "1000000");
  CHECK_EQ(clean("11111111111111111111"), "111111111111");
  CHECK_EQ(clean("12345678901234567890 x"), "123456789012 x");
  // The cap applies per run.
  CHECK_EQ(clean("123 456"), "123 456");
}

TEST(text_removes_emote_spans) {
  const std::string raw = "hi Kappa there PogChamp";
  CHECK_EQ(cleanChatText(raw, {{3, 8}, {15, 23}}), "hi there");
  // Bad ranges from a provider must not crash or read out of bounds.
  CHECK_EQ(cleanChatText("abc", {{1, 500}}), "a");
  CHECK_EQ(cleanChatText("abc", {{500, 600}}), "abc");
  CHECK_EQ(cleanChatText("abc", {{2, 1}}), "abc");
}

TEST(text_bounds_raw_input) {
  CleanupOptions options;
  options.maxRawBytes = 10;
  CHECK_EQ(cleanChatText("abcdefghijklmnop", {}, options), "abcdefghij");
  // A cut through a multibyte character drops the partial character.
  CHECK_EQ(cleanChatText("abcdefghi\xC3\xA9", {}, options), "abcdefghi");
}

TEST(text_folds_to_ascii_the_voice_can_read) {
  CHECK_EQ(foldToSpeechAscii("caf\xC3\xA9"), "cafe");
  CHECK_EQ(foldToSpeechAscii("\xC5\xBDi\xC5\xBE" "ek"), "Zizek");
  CHECK_EQ(foldToSpeechAscii("stra\xC3\x9F" "e"), "strasse");
  CHECK_EQ(foldToSpeechAscii("hello \xE4\xBD\xA0\xE5\xA5\xBD world"), "hello world");
  CHECK_EQ(foldToSpeechAscii("a\xE4\xBD\xA0" "b"), "a b");
  CHECK_EQ(foldToSpeechAscii("\xF0\x9F\x98\x80\xF0\x9F\x98\x80"), "");
}

TEST(text_detects_speakable_content) {
  CHECK(hasSpeakableContent("a"));
  CHECK(hasSpeakableContent("7"));
  CHECK(!hasSpeakableContent(""));
  CHECK(!hasSpeakableContent("?! ... :)"));
}

TEST(text_truncates_at_word_boundaries) {
  CHECK_EQ(truncateAtWordBoundary("hello world again", 11), "hello world");
  CHECK_EQ(truncateAtWordBoundary("hello world again", 13), "hello world");
  CHECK_EQ(truncateAtWordBoundary("hello world again", 99), "hello world again");
  CHECK_EQ(truncateAtWordBoundary("abcdefghij", 5), "abcde");
  CHECK_EQ(truncateAtWordBoundary("abc", 0), "");
  const std::string cut = truncateAtWordBoundary("\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9", 3);
  CHECK_EQ(countCodepoints(cut), std::size_t{3});
  CHECK(isValidUtf8(cut));
}

TEST(text_makes_display_names_speakable) {
  CHECK_EQ(speakableDisplayName("Cool_Guy-99"), "Cool Guy 99");
  CHECK_EQ(speakableDisplayName("  Sam  "), "Sam");
  CHECK_EQ(speakableDisplayName("___"), "");
  CHECK_EQ(speakableDisplayName("\xE4\xBD\xA0\xE5\xA5\xBD"), "");
  CHECK(speakableDisplayName(std::string(200, 'x')).size() <= 32);
}

TEST(text_random_bytes_always_give_safe_output) {
  std::mt19937 rng(12345);
  for (int round = 0; round < 3000; ++round) {
    std::string raw(rng() % 300, '\0');
    for (char& c : raw) c = static_cast<char>(rng() & 0xFF);
    const std::string cleaned = clean(raw);
    CHECK(isValidUtf8(cleaned));
    const std::string ascii = foldToSpeechAscii(cleaned);
    CHECK(isPrintableAscii(ascii));
    const std::string cut = truncateAtWordBoundary(cleaned, 40);
    CHECK(isValidUtf8(cut));
    CHECK(countCodepoints(cut) <= 40);
  }
}
