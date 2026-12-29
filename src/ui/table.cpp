#include "bord/ui/table.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

#include "bord/term/utf8.hpp"
#include "bord/ui/layout.hpp"
#include "bord/ui/text.hpp"

namespace bord::ui {

namespace {

constexpr std::size_t kMaxColumns{64U};

void draw_scroll_bar(Canvas& canvas, const std::size_t count, const std::size_t offset, const Theme& theme) noexcept {
    const std::size_t h{canvas.height()};
    if ((canvas.width() == 0U) || (h == 0U) || (count <= h)) {
        return;
    }
    const std::uint16_t x{static_cast<std::uint16_t>(canvas.width() - 1U)};
    const std::size_t thumb{std::max<std::size_t>(1U, (h * h) / count)};
    const std::size_t max_offset{count - h};
    const std::size_t pos{(std::min(offset, max_offset) * (h - thumb)) / max_offset};
    canvas.vline(x, 0U, canvas.height(), U'│', theme.border);
    canvas.vline(x, static_cast<std::uint16_t>(pos), static_cast<std::uint16_t>(thumb), U'█', theme.accent);
}

using CellRects = std::array<Rect, kMaxColumns>;

void draw_header(Canvas& canvas, const takt::Span<const TableColumn> columns, const CellRects& cells,
                 const std::size_t ncols, const Theme& theme, const TableSort sort) noexcept {
    term::Style header{theme.title};
    header.attrs = static_cast<std::uint8_t>(header.attrs | term::attr::kUnderline);
    canvas.fill_rect(Rect{0U, 0U, canvas.width(), 1U}, header);
    for (std::size_t c{0U}; c < ncols; ++c) {
        const Rect& cell{cells[c]};
        if (cell.empty()) {
            continue;
        }
        std::string title{};
        if ((sort.column >= 0) && (static_cast<std::size_t>(sort.column) == c)) {
            const std::uint16_t room{static_cast<std::uint16_t>((cell.width > 2U) ? (cell.width - 2U) : 0U)};
            title = fit_text(columns[c].title, room);
            title.append(sort.descending ? " ▼" : " ▲");
        } else {
            title = fit_text(columns[c].title, cell.width);
        }
        Canvas sub{canvas.sub(cell)};
        sub.text_aligned(0U, fit_text(title, cell.width), header, columns[c].align);
    }
}

void draw_rows(Canvas& body, const ListState& state, const takt::Span<const TableColumn> columns,
               const takt::Span<const std::vector<std::string>> rows, const CellRects& cells, const std::size_t ncols,
               const std::uint16_t width, const Theme& theme, const bool focused) noexcept {
    const std::size_t count{rows.size()};
    const std::size_t body_height{body.height()};
    term::Style selected_style{theme.selection};
    if (!focused) {
        selected_style = theme.muted;
        selected_style.attrs = static_cast<std::uint8_t>(selected_style.attrs | term::attr::kReverse);
    }
    const std::size_t first{std::min(state.offset, (count > body_height) ? (count - body_height) : 0U)};
    for (std::size_t row{0U}; (row < body_height) && ((first + row) < count); ++row) {
        const std::vector<std::string>& cols{rows[first + row]};
        const bool is_selected{(first + row) == state.selected};
        const std::uint16_t y{static_cast<std::uint16_t>(row)};
        const term::Style style{is_selected ? selected_style : theme.text};
        if (is_selected) {
            body.fill_rect(Rect{0U, y, width, 1U}, style);
        }
        for (std::size_t c{0U}; (c < ncols) && (c < cols.size()); ++c) {
            if (cells[c].empty()) {
                continue;
            }
            Canvas sub{body.sub(Rect{cells[c].x, y, cells[c].width, 1U})};
            sub.text_aligned(0U, fit_text(cols[c], cells[c].width), style, columns[c].align);
        }
    }
    draw_scroll_bar(body, count, first, theme);
}

}  // namespace

void draw_table(Canvas& canvas, const ListState& state, const takt::Span<const TableColumn> columns,
                const takt::Span<const std::vector<std::string>> rows, const Theme& theme, const bool focused,
                const TableSort sort) noexcept {
    if ((canvas.width() == 0U) || (canvas.height() == 0U)) {
        return;
    }
    const std::size_t ncols{std::min(columns.size(), kMaxColumns)};
    const std::uint16_t body_height{static_cast<std::uint16_t>(canvas.height() - 1U)};
    const bool bar{rows.size() > body_height};
    const std::uint16_t width{static_cast<std::uint16_t>(bar ? (canvas.width() - 1U) : canvas.width())};

    std::array<Constraint, kMaxColumns> constraints{};
    CellRects cells{};
    for (std::size_t c{0U}; c < ncols; ++c) {
        constraints[c] = columns[c].width;
    }
    if (ncols > 0U) {
        split_columns(Rect{0U, 0U, width, 1U}, takt::Span<const Constraint>{constraints.data(), ncols},
                      takt::Span<Rect>{cells.data(), ncols}, 1U);
    }
    draw_header(canvas, columns, cells, ncols, theme, sort);
    if (body_height == 0U) {
        return;
    }
    Canvas body{canvas.sub(Rect{0U, 1U, canvas.width(), body_height})};
    draw_rows(body, state, columns, rows, cells, ncols, width, theme, focused);
}

}  // namespace bord::ui
