/// @file cell.hpp
/// @brief A terminal cell: one glyph with its colours and attributes; colour depth and its detection.

#ifndef BORD_TERM_CELL_HPP
#define BORD_TERM_CELL_HPP

#include <array>
#include <cstddef>
#include <cstdint>

namespace bord::term {

/// A colour: the terminal's default, one of the 256 indexed colours (0-15 are the 16 ANSI colours), or 24-bit RGB.
struct Color final {
    enum class Kind : std::uint8_t { kDefault, kIndexed, kRgb };
    Kind kind{Kind::kDefault};
    std::uint8_t index{0U};  ///< kIndexed only.
    std::uint8_t r{0U};      ///< kRgb only.
    std::uint8_t g{0U};
    std::uint8_t b{0U};

    [[nodiscard]] static constexpr Color default_color() noexcept { return Color{}; }
    [[nodiscard]] static constexpr Color indexed(const std::uint8_t i) noexcept {
        return Color{Kind::kIndexed, i, 0U, 0U, 0U};
    }
    [[nodiscard]] static constexpr Color rgb(const std::uint8_t red, const std::uint8_t green,
                                             const std::uint8_t blue) noexcept {
        return Color{Kind::kRgb, 0U, red, green, blue};
    }
};

/// Two colours are equal when they would be written the same (fields a kind does not use are ignored).
[[nodiscard]] constexpr bool operator==(const Color& a, const Color& b) noexcept {
    bool same{a.kind == b.kind};
    if (same && (a.kind == Color::Kind::kIndexed)) {
        same = a.index == b.index;
    } else if (same && (a.kind == Color::Kind::kRgb)) {
        same = (a.r == b.r) && (a.g == b.g) && (a.b == b.b);
    } else {
        // kDefault, or different kinds: nothing more to compare.
    }
    return same;
}
[[nodiscard]] constexpr bool operator!=(const Color& a, const Color& b) noexcept { return !(a == b); }

/// Text attributes, combined as bit flags in Style::attrs.
namespace attr {
constexpr std::uint8_t kNone{0x00U};
constexpr std::uint8_t kBold{0x01U};
constexpr std::uint8_t kDim{0x02U};
constexpr std::uint8_t kItalic{0x04U};
constexpr std::uint8_t kUnderline{0x08U};
constexpr std::uint8_t kReverse{0x10U};
constexpr std::uint8_t kStrike{0x20U};
}  // namespace attr

struct Style final {
    Color fg{};
    Color bg{};
    std::uint8_t attrs{attr::kNone};
};
[[nodiscard]] constexpr bool operator==(const Style& a, const Style& b) noexcept {
    return (a.fg == b.fg) && (a.bg == b.bg) && (a.attrs == b.attrs);
}
[[nodiscard]] constexpr bool operator!=(const Style& a, const Style& b) noexcept { return !(a == b); }

/// One cell of the screen. A wide glyph (width 2) occupies its cell and the next one; the next one has width 0
/// and ch 0 (a continuation cell). What is drawn over the character belongs to its cell: an accent, a vowel sign, the
/// vowel of a Hangul syllable (is_mark() in utf8.hpp). Without them, different names would look the same.
struct Cell final {
    static constexpr std::size_t kMaxMarks{3U};  ///< more are left out
    char32_t ch{U' '};
    Style style{};
    std::uint8_t width{1U};
    std::array<char32_t, kMaxMarks> marks{};  ///< 0: no more
};
[[nodiscard]] constexpr bool operator==(const Cell& a, const Cell& b) noexcept {
    bool same{(a.ch == b.ch) && (a.style == b.style) && (a.width == b.width)};
    for (std::size_t i{0U}; i < Cell::kMaxMarks; ++i) {
        same = same && (a.marks[i] == b.marks[i]);
    }
    return same;
}
[[nodiscard]] constexpr bool operator!=(const Cell& a, const Cell& b) noexcept { return !(a == b); }

/// How many colours the terminal shows.
enum class ColorDepth : std::uint8_t {
    kMono,       ///< No colour at all (NO_COLOR, TERM=dumb): attributes only.
    kAnsi16,     ///< The 16 ANSI colours.
    kIndexed256, ///< The xterm 256-colour palette.
    kTrueColor,  ///< 24-bit RGB.
};

/// Picks the colour depth from the environment, without reading it (the caller passes the values; nullptr when a
/// variable is unset). Rules, first match wins: @p no_color set and non-empty -> kMono; @p term unset, empty or
/// "dumb" -> kMono; @p colorterm "truecolor" or "24bit" -> kTrueColor; @p term containing "256color" ->
/// kIndexed256; @p term containing "truecolor" or "direct" -> kTrueColor; otherwise kAnsi16.
[[nodiscard]] ColorDepth detect_color_depth(const char* term, const char* colorterm, const char* no_color) noexcept;

/// The nearest colour that @p depth can show: RGB -> the 6x6x6 cube or grey ramp of the 256 palette (kIndexed256)
/// or the nearest of the 16 ANSI colours (kAnsi16); indexed 16-255 -> the nearest ANSI colour (kAnsi16); anything
/// -> default (kMono). A colour @p depth can show is returned unchanged.
[[nodiscard]] Color downgrade(Color color, ColorDepth depth) noexcept;

}  // namespace bord::term

#endif  // BORD_TERM_CELL_HPP
