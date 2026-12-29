#include "bord/term/cell_buffer.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

#include "bord/term/utf8.hpp"

namespace bord::term {

namespace {

Cell blank_cell(const Style& style) noexcept {
    Cell blank{};
    blank.style = style;
    return blank;
}

}  // namespace

takt::Status CellBuffer::resize(const std::uint16_t columns, const std::uint16_t rows) noexcept {
    if ((columns > kMaxColumns) || (rows > kMaxRows)) {
        return takt::Status::kResourceLimit;
    }
    cells_.assign(static_cast<std::size_t>(columns) * static_cast<std::size_t>(rows), Cell{});
    columns_ = columns;
    rows_ = rows;
    return takt::Status::kOk;
}

const Cell* CellBuffer::cell(const std::uint16_t x, const std::uint16_t y) const noexcept {
    if ((x >= columns_) || (y >= rows_)) {
        return nullptr;
    }
    return &cells_[(static_cast<std::size_t>(y) * columns_) + x];
}

std::uint8_t CellBuffer::put(const std::uint16_t x, const std::uint16_t y, const char32_t ch,
                             const Style& style) noexcept {
    if ((x >= columns_) || (y >= rows_)) {
        return 0U;
    }
    const std::uint8_t width{codepoint_width(ch)};
    if (width == 0U) {
        return 0U;
    }
    Cell* const row{&cells_[static_cast<std::size_t>(y) * columns_]};
    const bool fits{(width == 1U) || ((static_cast<std::size_t>(x) + 1U) < columns_)};

    // Break any wide glyph that this write overlaps, so no half glyph remains.
    if ((row[x].width == 0U) && (x > 0U)) {
        row[x - 1U] = blank_cell(row[x - 1U].style);
    }
    if (row[x].width == 2U) {
        row[x + 1U] = blank_cell(row[x + 1U].style);
    }
    if (fits && (width == 2U)) {
        if (row[x + 1U].width == 2U) {
            row[x + 2U] = blank_cell(row[x + 2U].style);
        }
    }

    if (!fits) {
        row[x] = blank_cell(style);
        return 1U;
    }
    row[x] = Cell{ch, style, width, {}};
    if (width == 2U) {
        row[x + 1U] = Cell{0U, style, 0U, {}};
    }
    return width;
}

std::uint8_t CellBuffer::put(const std::uint16_t x, const std::uint16_t y, const Cell& cell) noexcept {
    const Cell shown{cell};  // @p cell may be the one that is written
    const std::uint8_t taken{put(x, y, shown.ch, shown.style)};
    for (const char32_t mark : shown.marks) {
        if ((mark != 0U) && (taken == shown.width)) {  // else a blank stands for it
            add_mark(x, y, mark);
        }
    }
    return taken;
}

void CellBuffer::add_mark(const std::uint16_t x, const std::uint16_t y, const char32_t mark) noexcept {
    if ((x >= columns_) || (y >= rows_)) {
        return;
    }
    Cell& cell{cells_[(static_cast<std::size_t>(y) * columns_) + x]};
    if (cell.width == 0U) {
        return;
    }
    for (char32_t& place : cell.marks) {
        if (place == 0U) {
            place = mark;
            return;
        }
    }
}

std::uint16_t CellBuffer::put_text(const std::uint16_t x, const std::uint16_t y, const std::string_view text,
                                   const Style& style, const std::uint16_t max_x) noexcept {
    const std::uint16_t limit{std::min(max_x, columns_)};
    std::uint16_t cursor{x};
    std::uint16_t last{x};  // the character that a mark belongs to, once there is one
    std::size_t pos{0U};
    for (std::size_t guard{0U}; (guard < text.size()) && (pos < text.size()); ++guard) {
        const Utf8Step step{decode_utf8(text.substr(pos))};
        const std::uint8_t width{codepoint_width(step.ch)};
        if ((step.length == 0U) || ((width > 0U) && (cursor >= limit))) {
            break;
        }
        pos += step.length;
        if (width == 0U) {
            if ((cursor > x) && is_mark(step.ch)) {
                add_mark(last, y, step.ch);
            }
            continue;
        }
        if ((width == 2U) && ((static_cast<std::size_t>(cursor) + 2U) > limit)) {
            cursor = static_cast<std::uint16_t>(cursor + put(cursor, y, U' ', style));
            break;
        }
        last = cursor;
        cursor = static_cast<std::uint16_t>(cursor + put(cursor, y, step.ch, style));
    }
    return (cursor > x) ? static_cast<std::uint16_t>(cursor - x) : static_cast<std::uint16_t>(0U);
}

void CellBuffer::fill(const char32_t ch, const Style& style) noexcept {
    Cell value{};
    value.ch = ch;
    value.style = style;
    value.width = 1U;
    std::fill(cells_.begin(), cells_.end(), value);
}

void CellBuffer::copy_from(const CellBuffer& other) noexcept {
    const std::uint16_t cols{std::min(columns_, other.columns_)};
    const std::uint16_t rows{std::min(rows_, other.rows_)};
    if ((cols == 0U) || (rows == 0U)) {
        return;
    }
    for (std::uint16_t y{0U}; y < rows; ++y) {
        Cell* const dst{&cells_[static_cast<std::size_t>(y) * columns_]};
        const Cell* const src{&other.cells_[static_cast<std::size_t>(y) * other.columns_]};
        std::copy(src, src + cols, dst);
        if (cols < columns_) {
            // The copied region ends here: no half glyph may straddle its edge.
            if (dst[cols - 1U].width == 2U) {
                dst[cols - 1U] = blank_cell(dst[cols - 1U].style);
            }
            if (dst[cols].width == 0U) {
                dst[cols] = blank_cell(dst[cols].style);
            }
        }
    }
}

bool operator==(const CellBuffer& a, const CellBuffer& b) noexcept {
    if ((a.columns() != b.columns()) || (a.rows() != b.rows())) {
        return false;
    }
    for (std::uint16_t y{0U}; y < a.rows(); ++y) {
        for (std::uint16_t x{0U}; x < a.columns(); ++x) {
            if (*a.cell(x, y) != *b.cell(x, y)) {
                return false;
            }
        }
    }
    return true;
}

}  // namespace bord::term
