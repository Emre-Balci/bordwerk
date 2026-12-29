/// @file canvas.hpp
/// @brief A clipped, translated view on a cell buffer: where widgets draw.

#ifndef BORD_UI_CANVAS_HPP
#define BORD_UI_CANVAS_HPP

#include <cstdint>
#include <string_view>

#include "bord/term/cell.hpp"
#include "bord/term/cell_buffer.hpp"

namespace bord::ui {

/// A rectangle of cells. x, y are relative to whatever it is placed in (the screen, or a Canvas).
struct Rect final {
    std::uint16_t x{0U};
    std::uint16_t y{0U};
    std::uint16_t width{0U};
    std::uint16_t height{0U};

    [[nodiscard]] constexpr bool empty() const noexcept { return (width == 0U) || (height == 0U); }
    /// The rectangle shrunk by @p n cells on every side (empty when too small).
    [[nodiscard]] Rect inset(std::uint16_t n) const noexcept;
    /// The overlap of two rectangles in the same coordinates (empty when none; then x, y are 0).
    [[nodiscard]] Rect intersect(const Rect& other) const noexcept;
    [[nodiscard]] constexpr bool contains(const std::uint16_t px, const std::uint16_t py) const noexcept {
        return (px >= x) && (py >= y) && ((px - x) < width) && ((py - y) < height);
    }
};
[[nodiscard]] constexpr bool operator==(const Rect& a, const Rect& b) noexcept {
    return (a.x == b.x) && (a.y == b.y) && (a.width == b.width) && (a.height == b.height);
}

enum class Align : std::uint8_t { kLeft, kCenter, kRight };

/// The glyph sets of box(): single ┌─┐, double ╔═╗, rounded ╭─╮, heavy ┏━┓, ascii +-+.
enum class BoxStyle : std::uint8_t { kSingle, kDouble, kRounded, kHeavy, kAscii };

/// Drawing never fails: whatever falls outside the canvas is clipped. Coordinates are relative to the canvas.
/// A Canvas does not own its buffer; it must not outlive it.
class Canvas final {
public:
    /// The whole of @p buffer.
    explicit Canvas(term::CellBuffer& buffer) noexcept;
    /// The part @p area of @p buffer (in buffer coordinates), clipped to the buffer.
    Canvas(term::CellBuffer& buffer, const Rect& area) noexcept;

    [[nodiscard]] std::uint16_t width() const noexcept { return area_.width; }
    [[nodiscard]] std::uint16_t height() const noexcept { return area_.height; }
    /// The canvas's area in buffer coordinates.
    [[nodiscard]] const Rect& area() const noexcept { return area_; }
    /// The canvas's own bounds: {0, 0, width, height}.
    [[nodiscard]] Rect bounds() const noexcept { return Rect{0U, 0U, area_.width, area_.height}; }

    /// A canvas on @p relative (in this canvas's coordinates), clipped to this canvas.
    [[nodiscard]] Canvas sub(const Rect& relative) const noexcept;

    /// One glyph; wide glyphs take two cells. @return the cells taken (0 when clipped).
    std::uint8_t put(std::uint16_t x, std::uint16_t y, char32_t ch, const term::Style& style) noexcept;
    /// The same for what another cell shows: its character with its marks, in its style.
    std::uint8_t put(std::uint16_t x, std::uint16_t y, const term::Cell& cell) noexcept;

    /// Adds @p mark (term::is_mark()) to the character at (@p x, @p y).
    void add_mark(std::uint16_t x, std::uint16_t y, char32_t mark) noexcept;

    /// UTF-8 @p text from (@p x, @p y), cut at the canvas's right edge, marks with the characters before them.
    /// @return the cells taken.
    std::uint16_t text(std::uint16_t x, std::uint16_t y, std::string_view text, const term::Style& style) noexcept;

    /// @p text on row @p y, aligned in the canvas's width. Text wider than the canvas is cut and ends with '…'.
    void text_aligned(std::uint16_t y, std::string_view text, const term::Style& style, Align align) noexcept;

    /// Every cell of the canvas: @p ch in @p style.
    void fill(const term::Style& style, char32_t ch = U' ') noexcept;
    /// The cells of @p r (canvas coordinates): @p ch in @p style.
    void fill_rect(const Rect& r, const term::Style& style, char32_t ch = U' ') noexcept;
    /// Changes the style of the cells of @p r but keeps their glyphs (selection highlight, flashes).
    void restyle(const Rect& r, const term::Style& style) noexcept;

    void hline(std::uint16_t x, std::uint16_t y, std::uint16_t length, char32_t ch, const term::Style& style) noexcept;
    void vline(std::uint16_t x, std::uint16_t y, std::uint16_t length, char32_t ch, const term::Style& style) noexcept;

    /// The border of @p r (canvas coordinates) in @p box glyphs; nothing when @p r is narrower or lower than 2.
    /// A non-empty @p title is written on the top edge, from x + 2, as " title ", cut to fit.
    void box(const Rect& r, BoxStyle box, const term::Style& style, std::string_view title = {}) noexcept;

private:
    term::CellBuffer* buffer_;
    Rect area_;
};

}  // namespace bord::ui

#endif  // BORD_UI_CANVAS_HPP
