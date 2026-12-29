/// @file utf8.hpp
/// @brief UTF-8 decoding and encoding, and the display width of a code point.

#ifndef BORD_TERM_UTF8_HPP
#define BORD_TERM_UTF8_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace bord::term {

/// The result of decoding one code point.
struct Utf8Step final {
    char32_t ch{0U};          ///< The code point; U+FFFD for an invalid or overlong sequence or a surrogate.
    std::uint8_t length{0U};  ///< Bytes consumed: 1-4; 0 only when the input is empty or the sequence is incomplete.
};

/// Decodes the code point at the start of @p text. An invalid byte gives U+FFFD with length 1, so a caller always
/// makes progress. A valid prefix cut short at the end of @p text gives length 0 (wait for more bytes).
[[nodiscard]] Utf8Step decode_utf8(std::string_view text) noexcept;

/// Appends the UTF-8 encoding of @p ch to @p out (U+FFFD for a surrogate or a value above U+10FFFF).
void append_utf8(char32_t ch, std::string& out) noexcept;

/// The number of cells @p ch takes: 0 for control characters, combining marks and zero-width characters; 2 for East
/// Asian wide and fullwidth characters and emoji presentation characters; 1 otherwise. From the Unicode data
/// (scripts/width-table.py).
[[nodiscard]] std::uint8_t codepoint_width(char32_t ch) noexcept;

/// Whether @p ch takes no cell because it is drawn over the character before it: an accent, a vowel sign, the vowel or
/// the last consonant of a Hangul syllable. Not so what only says how others are to be shown (variation selectors,
/// joiners, directions): that is left out.
[[nodiscard]] bool is_mark(char32_t ch) noexcept;

/// Whether terminals and their fonts disagree about the width of characters like @p ch (symbols, pictures, icons in
/// private use, and the arrows, dots and quotation marks that some show two cells wide): after writing one, the cursor
/// may not be where codepoint_width() says.
[[nodiscard]] bool width_varies(char32_t ch) noexcept;

/// The number of cells @p text takes: the sum of codepoint_width over its code points.
[[nodiscard]] std::size_t text_width(std::string_view text) noexcept;

}  // namespace bord::term

#endif  // BORD_TERM_UTF8_HPP
