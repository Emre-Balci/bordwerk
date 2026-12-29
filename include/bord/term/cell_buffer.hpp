/// @file cell_buffer.hpp
/// @brief A grid of cells: what the screen should show.

#ifndef BORD_TERM_CELL_BUFFER_HPP
#define BORD_TERM_CELL_BUFFER_HPP

#include <cstdint>
#include <string_view>
#include <vector>

#include "takt/core/status.hpp"
#include "bord/term/cell.hpp"

namespace bord::term {

/// The largest grid accepted, in cells.
constexpr std::uint16_t kMaxColumns{1000U};
constexpr std::uint16_t kMaxRows{500U};

class CellBuffer final {
public:
    CellBuffer() noexcept = default;

    /// Resizes to @p columns x @p rows. Every cell becomes a blank in the default style.
    /// @return kOk; kResourceLimit above kMaxColumns or kMaxRows (the buffer is unchanged). 0 x 0 is allowed.
    [[nodiscard]] takt::Status resize(std::uint16_t columns, std::uint16_t rows) noexcept;

    [[nodiscard]] std::uint16_t columns() const noexcept { return columns_; }
    [[nodiscard]] std::uint16_t rows() const noexcept { return rows_; }

    /// The cell at (@p x, @p y), or nullptr outside the grid.
    [[nodiscard]] const Cell* cell(std::uint16_t x, std::uint16_t y) const noexcept;

    /// Writes @p ch at (@p x, @p y). A width-2 glyph also takes the next cell (a continuation cell); one that does
    /// not fit in the last column is written as a blank. Overwriting either half of a wide glyph blanks the other
    /// half, so the grid never holds half a glyph. A width-0 code point writes nothing.
    /// @return the cells taken (0, 1 or 2); 0 outside the grid.
    std::uint8_t put(std::uint16_t x, std::uint16_t y, char32_t ch, const Style& style) noexcept;
    /// The same for what another cell shows: its character with its marks, in its style.
    std::uint8_t put(std::uint16_t x, std::uint16_t y, const Cell& cell) noexcept;

    /// Adds @p mark (is_mark()) to the character at (@p x, @p y): nothing happens when that has Cell::kMaxMarks of
    /// them, or for a continuation cell.
    void add_mark(std::uint16_t x, std::uint16_t y, char32_t mark) noexcept;

    /// Writes the UTF-8 @p text from (@p x, @p y) to the right, stopping at the grid's edge or at @p max_x
    /// (exclusive), marks with the characters before them. @return the cells taken.
    std::uint16_t put_text(std::uint16_t x, std::uint16_t y, std::string_view text, const Style& style,
                           std::uint16_t max_x = kMaxColumns) noexcept;

    /// Sets every cell to @p ch (width 1) in @p style.
    void fill(char32_t ch, const Style& style) noexcept;

    /// Copies @p other's cells where both grids overlap; cells outside @p other stay as they are.
    void copy_from(const CellBuffer& other) noexcept;

private:
    std::vector<Cell> cells_{};
    std::uint16_t columns_{0U};
    std::uint16_t rows_{0U};
};

[[nodiscard]] bool operator==(const CellBuffer& a, const CellBuffer& b) noexcept;

}  // namespace bord::term

#endif  // BORD_TERM_CELL_BUFFER_HPP
