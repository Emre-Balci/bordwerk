#include "bord/term/screen.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>

#include "bord/term/utf8.hpp"

namespace bord::term {

namespace {

void append_number(const unsigned value, std::string& out) {
    std::array<char, 12> digits{};
    std::size_t count{0U};
    unsigned rest{value};
    do {
        digits[count] = static_cast<char>('0' + static_cast<int>(rest % 10U));
        ++count;
        rest /= 10U;
    } while ((rest != 0U) && (count < digits.size()));
    while (count > 0U) {
        --count;
        out.push_back(digits[count]);
    }
}

void append_param(const unsigned value, std::string& out) {
    out.push_back(';');
    append_number(value, out);
}

void append_color(const Color& color, const bool foreground, std::string& out) {
    if (color.kind == Color::Kind::kIndexed) {
        const unsigned i{color.index};
        if (i < 8U) {
            append_param((foreground ? 30U : 40U) + i, out);
        } else if (i < 16U) {
            append_param((foreground ? 90U : 100U) + (i - 8U), out);
        } else {
            append_param(foreground ? 38U : 48U, out);
            append_param(5U, out);
            append_param(i, out);
        }
    } else if (color.kind == Color::Kind::kRgb) {
        append_param(foreground ? 38U : 48U, out);
        append_param(2U, out);
        append_param(color.r, out);
        append_param(color.g, out);
        append_param(color.b, out);
    } else {
        // Default colour: nothing to select after the reset.
    }
}

void append_cup(const std::uint16_t x, const std::uint16_t y, std::string& out) {
    out += "\x1b[";
    append_number(static_cast<unsigned>(y) + 1U, out);
    out.push_back(';');
    append_number(static_cast<unsigned>(x) + 1U, out);
    out.push_back('H');
}

/// Where the terminal's cursor is and what style it holds, as far as render() knows.
struct Pen final {
    bool style_known{false};
    Style style{};
    std::uint16_t x{0U};  ///< x == columns means "unknown" (also the deferred-wrap state after the last column).
    std::uint16_t y{0U};
    bool wrote_sgr{false};
};

bool cell_changed(const CellBuffer& back, const CellBuffer& front, const std::uint16_t x, const std::uint16_t y) {
    const Cell* const now{back.cell(x, y)};
    const Cell* const before{front.cell(x, y)};
    if ((now == nullptr) || (before == nullptr) || (now->width == 0U)) {
        return false;  // Continuation cells are written with their head.
    }
    bool changed{*now != *before};
    if ((!changed) && (now->width == 2U) && ((x + 1U) < back.columns())) {
        const auto next{static_cast<std::uint16_t>(x + 1U)};
        changed = *back.cell(next, y) != *front.cell(next, y);
    }
    return changed;
}

/// How many cells after its own this terminal may give to the glyph of @p cell: one when it takes it for a wide one,
/// and one for each mark, as old terminals do with vowel signs. 0: bordwerk and the terminal agree about its width.
std::uint32_t uncertain_cells(const Cell& cell) noexcept {
    std::uint32_t cells{width_varies(cell.ch) ? 1U : 0U};
    for (const char32_t mark : cell.marks) {
        cells += (mark != 0U) ? 1U : 0U;
    }
    return cells;
}

void write_cell(const Cell& cell, const std::uint16_t x, const std::uint16_t y, const std::uint16_t columns,
                const ColorDepth depth, Pen& pen, std::string& out) {
    if ((pen.x != x) || (pen.y != y)) {
        append_cup(x, y, out);
    }
    if ((!pen.style_known) || (pen.style != cell.style)) {
        append_sgr(cell.style, depth, out);
        pen.style = cell.style;
        pen.style_known = true;
        pen.wrote_sgr = true;
    }
    const bool varies{uncertain_cells(cell) > 0U};
    if (varies && ((cell.width == 2U) || ((x + 1U) == columns))) {
        // Where this terminal takes it for a narrow one, its second cell would keep what was there; and where it takes
        // one in the last column for a wide one, it draws nothing at all.
        out.append(cell.width, ' ');
        append_cup(x, y, out);
    }
    append_utf8(cell.ch, out);
    for (const char32_t mark : cell.marks) {
        if (mark != 0U) {
            append_utf8(mark, out);
        }
    }
    // Where this terminal takes it for wider or narrower, its cursor is somewhere else now: the next cell is placed.
    pen.x = varies ? columns : static_cast<std::uint16_t>(x + cell.width);
    pen.y = y;
    // At the last column the wrap is deferred: the position is unknown from here, and never matches a real column.
    pen.x = std::min(pen.x, columns);
}

/// Writes the cells of row @p y that the terminal does not show yet; whether there were any.
bool render_row(const CellBuffer& back, const CellBuffer& front, const std::uint16_t y, const ColorDepth depth,
                Pen& pen, std::string& out) {
    const std::uint16_t columns{back.columns()};
    bool wrote_any{false};
    std::uint32_t covered{0U};  // the cells before this one may have been covered by a glyph: written again
    for (std::uint16_t x{0U}; x < columns; ++x) {
        const Cell& cell{*back.cell(x, y)};
        if (((x < covered) && (cell.width > 0U)) || cell_changed(back, front, x, y)) {
            write_cell(cell, x, y, columns, depth, pen, out);
            const std::uint32_t uncertain{uncertain_cells(cell)};
            covered = (uncertain > 0U) ? std::max(covered, x + std::uint32_t{cell.width} + uncertain) : covered;
            wrote_any = true;
        }
    }
    return wrote_any;
}

}  // namespace

void append_sgr(const Style& style, const ColorDepth depth, std::string& out) noexcept {
    out += "\x1b[0";
    if ((style.attrs & attr::kBold) != 0U) {
        out += ";1";
    }
    if ((style.attrs & attr::kDim) != 0U) {
        out += ";2";
    }
    if ((style.attrs & attr::kItalic) != 0U) {
        out += ";3";
    }
    if ((style.attrs & attr::kUnderline) != 0U) {
        out += ";4";
    }
    if ((style.attrs & attr::kReverse) != 0U) {
        out += ";7";
    }
    if ((style.attrs & attr::kStrike) != 0U) {
        out += ";9";
    }
    append_color(downgrade(style.fg, depth), true, out);
    append_color(downgrade(style.bg, depth), false, out);
    out.push_back('m');
}

takt::Status Screen::resize(const std::uint16_t columns, const std::uint16_t rows) noexcept {
    const takt::Status back_status{back_.resize(columns, rows)};
    if (back_status != takt::Status::kOk) {
        return back_status;
    }
    const takt::Status front_status{front_.resize(columns, rows)};
    if (front_status != takt::Status::kOk) {
        return front_status;
    }
    full_redraw_ = true;
    return takt::Status::kOk;
}

void Screen::set_cursor(const bool visible, const std::uint16_t x, const std::uint16_t y) noexcept {
    if (visible && cursor_visible_ && ((x != cursor_x_) || (y != cursor_y_))) {
        // The terminal's cursor must move: forget that it was told, so render() sends the position again.
        cursor_shown_ = false;
    }
    cursor_visible_ = visible;
    cursor_x_ = x;
    cursor_y_ = y;
}

void Screen::render(std::string& out, const ColorDepth depth) noexcept {
    const std::uint16_t columns{back_.columns()};
    const std::uint16_t rows{back_.rows()};
    if ((front_.columns() != columns) || (front_.rows() != rows)) {
        if (front_.resize(columns, rows) != takt::Status::kOk) {
            return;
        }
        full_redraw_ = true;
    }

    bool wrote_any{false};
    if (full_redraw_) {
        out += "\x1b[0m\x1b[2J";
        front_.fill(U' ', Style{});  // The terminal is blank now: blank cells need no writing.
        wrote_any = true;
    }

    Pen pen{};
    pen.x = columns;
    pen.y = rows;
    for (std::uint16_t y{0U}; y < rows; ++y) {
        wrote_any = render_row(back_, front_, y, depth, pen, out) || wrote_any;
    }
    if (pen.wrote_sgr) {
        out += "\x1b[0m";
    }

    if (cursor_visible_) {
        if (wrote_any || (!cursor_shown_)) {
            append_cup(cursor_x_, cursor_y_, out);
        }
        if (!cursor_shown_) {
            out += "\x1b[?25h";
            cursor_shown_ = true;
        }
    } else if (cursor_shown_) {
        out += "\x1b[?25l";
        cursor_shown_ = false;
    } else {
        // Hidden and was hidden: nothing to tell the terminal.
    }

    front_.copy_from(back_);
    full_redraw_ = false;
}

}  // namespace bord::term
