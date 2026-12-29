#include "test_framework.hpp"

// Tests of bord/term/utf8.hpp.

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#include "bord/term/utf8.hpp"

using bord::term::append_utf8;
using bord::term::codepoint_width;
using bord::term::decode_utf8;
using bord::term::text_width;

TEST_CASE(utf8_decodes_ascii_and_multibyte) {
    CHECK(decode_utf8("a").ch == U'a');
    CHECK(decode_utf8("a").length == 1U);
    CHECK(decode_utf8("\xC3\xA9").ch == char32_t{0xE9U});
    CHECK(decode_utf8("\xC3\xA9").length == 2U);
    CHECK(decode_utf8("\xE4\xB8\xAD").ch == char32_t{0x4E2DU});
    CHECK(decode_utf8("\xE4\xB8\xAD").length == 3U);
    CHECK(decode_utf8("\xF0\x9F\x98\x80zz").ch == char32_t{0x1F600U});
    CHECK(decode_utf8("\xF0\x9F\x98\x80zz").length == 4U);
}

TEST_CASE(utf8_invalid_input_makes_progress) {
    CHECK(decode_utf8("\x80").ch == char32_t{0xFFFDU});
    CHECK(decode_utf8("\x80").length == 1U);
    CHECK(decode_utf8("\xFF").length == 1U);
    CHECK(decode_utf8("\xC0\x80").ch == char32_t{0xFFFDU});  // Overlong.
    CHECK(decode_utf8("\xC0\x80").length == 1U);
    CHECK(decode_utf8("\xE0\x80\x80").ch == char32_t{0xFFFDU});
    CHECK(decode_utf8("\xE0\x80\x80").length == 1U);
    CHECK(decode_utf8("\xED\xA0\x80").ch == char32_t{0xFFFDU});  // Surrogate.
    CHECK(decode_utf8("\xED\xA0\x80").length == 1U);
    CHECK(decode_utf8("\xF4\x90\x80\x80").length == 1U);  // Above U+10FFFF.
    CHECK(decode_utf8("\xE4\x41\x42").ch == char32_t{0xFFFDU});  // Bad continuation.
    CHECK(decode_utf8("\xE4\x41\x42").length == 1U);
}

TEST_CASE(utf8_truncated_input_waits) {
    CHECK(decode_utf8("").length == 0U);
    CHECK(decode_utf8("\xE4").length == 0U);
    CHECK(decode_utf8("\xE4\xB8").length == 0U);
    CHECK(decode_utf8("\xF0\x9F\x98").length == 0U);
}

TEST_CASE(utf8_append_round_trips) {
    const std::array<char32_t, 11> samples{{U'a', char32_t{0x7FU}, char32_t{0x80U}, char32_t{0xE9U}, char32_t{0x7FFU},
                                char32_t{0x800U}, char32_t{0x4E2DU}, char32_t{0xFFFFU}, char32_t{0x10000U},
                                char32_t{0x1F600U}, char32_t{0x10FFFFU}}};
    for (const char32_t ch : samples) {
        std::string out;
        append_utf8(ch, out);
        const auto step{decode_utf8(out)};
        CHECK(step.ch == ch);
        CHECK(static_cast<std::size_t>(step.length) == out.size());
    }
    std::string bad;
    append_utf8(char32_t{0xD800U}, bad);
    append_utf8(char32_t{0x110000U}, bad);
    CHECK(bad == "\xEF\xBF\xBD\xEF\xBF\xBD");
}

TEST_CASE(utf8_widths) {
    CHECK(codepoint_width(U'a') == 1U);
    CHECK(codepoint_width(char32_t{0xE9U}) == 1U);
    CHECK(codepoint_width(char32_t{0x0301U}) == 0U);
    CHECK(codepoint_width(char32_t{0x4E2DU}) == 2U);
    CHECK(codepoint_width(char32_t{0x1F600U}) == 2U);
    CHECK(codepoint_width(char32_t{0x0AU}) == 0U);
    CHECK(codepoint_width(char32_t{0x85U}) == 0U);
    CHECK(codepoint_width(char32_t{0xADU}) == 1U);
    CHECK(codepoint_width(char32_t{0x200BU}) == 0U);
    CHECK(codepoint_width(char32_t{0xFE0FU}) == 0U);
    CHECK(codepoint_width(char32_t{0xFEFFU}) == 0U);
    CHECK(codepoint_width(char32_t{0xAC00U}) == 2U);
    CHECK(codepoint_width(char32_t{0x3FFFDU}) == 2U);
    CHECK(codepoint_width(char32_t{0x3FFFEU}) == 1U);
    CHECK(codepoint_width(char32_t{0x10FFFFU}) == 1U);
}

// The characters that the old, hand-made table had wrong.
TEST_CASE(utf8_widths_of_symbols_and_marks) {
    for (const char32_t wide : {U'✅', U'❌', U'🚀', U'⚡', U'⭐', U'⏰', U'🟢', U'🫠', U'⌚', U'＃', U'가'}) {
        CHECK(codepoint_width(wide) == 2U);
    }
    for (const char32_t narrow : {U'✓', U'✗', U'⚙', U'★', U'⌕', U'●', U'▸', U'─', U'█', U'⠋', U'ı', U'ğ', U'→', U'…'}) {
        CHECK(codepoint_width(narrow) == 1U);
    }
    // Marks of Hebrew, Arabic, Devanagari, Thai, a Hangul vowel, and a mark for musical notes.
    for (const std::uint32_t mark : {0x05B0U, 0x064EU, 0x0941U, 0x0E34U, 0x1161U, 0x1D167U}) {
        CHECK(codepoint_width(static_cast<char32_t>(mark)) == 0U);
    }
    CHECK(text_width("\xE1\x84\x80\xE1\x85\xA1") == 2U);  // a syllable of two letters
    CHECK(text_width("ภาษาไทยที่นี่") == 9U);  // four of its letters are marks above others
}

// What is drawn over a letter, and what only says how letters are to be shown.
TEST_CASE(utf8_marks_are_drawn_and_format_characters_are_not) {
    for (const std::uint32_t mark :
         {0x0301U, 0x05B0U, 0x064EU, 0x0941U, 0x094DU, 0x0E34U, 0x0E49U, 0x1161U, 0x11ABU, 0x3099U, 0x20E3U}) {
        CHECK(bord::term::is_mark(static_cast<char32_t>(mark)));
    }
    for (const std::uint32_t other : {0x0000U, 0x0007U, 0x0061U, 0x00ADU, 0x061CU, 0x200BU, 0x200DU, 0x202EU, 0x2066U,
                                      0xFE0FU, 0xFEFFU, 0xE0041U, 0xAC00U, 0x1F680U}) {
        CHECK(!bord::term::is_mark(static_cast<char32_t>(other)));
    }
}

TEST_CASE(utf8_text_width_sums) {
    CHECK(text_width("") == 0U);
    CHECK(text_width("abc") == 3U);
    CHECK(text_width("e\xCC\x81") == 1U);
    CHECK(text_width("\xE4\xB8\xAD\xE6\x96\x87x") == 5U);
    CHECK(text_width("\xF0\x9F\x98\x80") == 2U);
    CHECK(text_width("a\xE4\xB8") == 1U);  // Truncated tail ignored.
}
