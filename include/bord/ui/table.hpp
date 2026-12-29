/// @file table.hpp
/// @brief A table: a header row and selectable rows of cells in columns.

#ifndef BORD_UI_TABLE_HPP
#define BORD_UI_TABLE_HPP

#include <cstddef>
#include <string>
#include <vector>

#include "bord/ui/canvas.hpp"
#include "bord/ui/layout.hpp"
#include "bord/ui/list.hpp"
#include "bord/ui/theme.hpp"
#include "takt/containers/span.hpp"

namespace bord::ui {

struct TableColumn final {
    std::string title{};
    Constraint width{Constraint::flex()};
    Align align{Align::kLeft};
};

/// Which column the table is sorted by, shown as ▲ or ▼ after its title. column < 0: not sorted.
struct TableSort final {
    int column{-1};
    bool descending{false};
};

/// Draws the header (theme.title, underlined) on the first row and @p rows below it, like draw_list(): the state's
/// selected row highlighted, scroll bar when needed. Column widths come from split_columns() with a gap of 1.
/// A row with fewer cells than columns leaves the rest blank. Navigation: list_navigate() with the canvas's area
/// minus its first row as the view.
void draw_table(Canvas& canvas, const ListState& state, takt::Span<const TableColumn> columns,
                takt::Span<const std::vector<std::string>> rows, const Theme& theme, bool focused,
                TableSort sort = TableSort{}) noexcept;

}  // namespace bord::ui

#endif  // BORD_UI_TABLE_HPP
