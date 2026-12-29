#include <string>
#include <vector>

#include "bord/term/cell_buffer.hpp"
#include "bord/term/utf8.hpp"
#include "bord/ui/canvas.hpp"
#include "bord/ui/list.hpp"
#include "bord/ui/table.hpp"
#include "test_framework.hpp"

// Tests of bord/ui/table.hpp.

namespace {

using bord::term::CellBuffer;
using bord::term::Style;
using bord::ui::Align;
using bord::ui::Canvas;
using bord::ui::Constraint;
using bord::ui::ListState;
using bord::ui::TableColumn;

using Row = std::vector<std::string>;

CellBuffer make(const std::uint16_t w, const std::uint16_t h) {
    CellBuffer b;
    CHECK(b.resize(w, h) == takt::Status::kOk);
    return b;
}

char32_t at(const CellBuffer& b, const std::uint16_t x, const std::uint16_t y) noexcept {
    const bord::term::Cell* c{b.cell(x, y)};
    return (c != nullptr) ? c->ch : U'?';
}

Style style_at(const CellBuffer& b, const std::uint16_t x, const std::uint16_t y) noexcept {
    const bord::term::Cell* c{b.cell(x, y)};
    return (c != nullptr) ? c->style : Style{};
}

std::string row_text(const CellBuffer& b, const std::uint16_t y) {
    std::string s{};
    for (std::uint16_t x{0U}; x < b.columns(); ++x) {
        const char32_t ch{at(b, x, y)};
        if (ch != 0U) {
            bord::term::append_utf8(ch, s);
        }
    }
    return s;
}

std::vector<TableColumn> columns() {
    std::vector<TableColumn> cols{};
    cols.push_back(TableColumn{"Name", Constraint::fixed(6U), Align::kLeft});
    cols.push_back(TableColumn{"Size", Constraint::fixed(5U), Align::kRight});
    cols.push_back(TableColumn{"Kind", Constraint::flex(), Align::kCenter});
    return cols;
}

}  // namespace

TEST_CASE(table_header_alignment_and_selection) {
    const bord::ui::Theme& theme{bord::ui::default_theme()};
    CellBuffer b{make(20U, 4U)};
    Canvas canvas{b};
    const std::vector<TableColumn> cols{columns()};
    const std::vector<Row> rows{Row{"ab", "12", "x"}, Row{"cd", "345", "yyy"}};
    ListState s{};
    s.selected = 1U;
    bord::ui::draw_table(canvas, s, takt::Span<const TableColumn>{cols.data(), cols.size()},
                         takt::Span<const Row>{rows.data(), rows.size()}, theme, true);
    // Columns: Name x0..5, Size x7..11, Kind x13..19 (width 7).
    CHECK(row_text(b, 0U) == "Name    Size  Kind  ");
    CHECK(row_text(b, 1U) == "ab        12    x   ");
    CHECK(at(b, 0U, 0U) == U'N');
    CHECK(at(b, 11U, 0U) == U'e');
    CHECK(at(b, 11U, 1U) == U'2');  // right aligned in 7..11
    CHECK(at(b, 16U, 1U) == U'x');  // centred in 13..19
    CHECK(at(b, 7U, 2U) == U' ');
    CHECK(at(b, 9U, 2U) == U'3');
    CHECK(at(b, 11U, 2U) == U'5');
    for (std::uint16_t x{0U}; x < 20U; ++x) {
        CHECK(style_at(b, x, 0U) == [&] {
            Style h{theme.title};
            h.attrs = static_cast<std::uint8_t>(h.attrs | bord::term::attr::kUnderline);
            return h;
        }());
        CHECK(style_at(b, x, 2U) == theme.selection);
    }
    CHECK(style_at(b, 0U, 1U) == theme.text);
    CHECK(style_at(b, 19U, 1U) == theme.text);
}

TEST_CASE(table_sort_arrows) {
    const bord::ui::Theme& theme{bord::ui::default_theme()};
    const std::vector<TableColumn> cols{columns()};
    const takt::Span<const TableColumn> cspan{cols.data(), cols.size()};
    const std::vector<Row> rows{Row{"ab", "1", "x"}};
    const ListState s{};
    {
        CellBuffer b{make(20U, 3U)};
        Canvas canvas{b};
        bord::ui::draw_table(canvas, s, cspan, takt::Span<const Row>{rows.data(), rows.size()}, theme, true,
                             bord::ui::TableSort{0, false});
        CHECK(row_text(b, 0U).substr(0U, 8U) == "Name \xE2\x96\xB2");
        CHECK(at(b, 5U, 0U) == U'▲');
    }
    {
        CellBuffer b{make(20U, 3U)};
        Canvas canvas{b};
        bord::ui::draw_table(canvas, s, cspan, takt::Span<const Row>{rows.data(), rows.size()}, theme, true,
                             bord::ui::TableSort{1, true});
        // Right-aligned in x7..11: "Size ▼" is 6 wide, so the title is cut to "Siz…" + " ▼".
        CHECK(at(b, 11U, 0U) == U'▼');
        CHECK(at(b, 10U, 0U) == U' ');
        CHECK(at(b, 9U, 0U) == U'…');
    }
    {
        CellBuffer b{make(20U, 3U)};
        Canvas canvas{b};
        bord::ui::draw_table(canvas, s, cspan, takt::Span<const Row>{rows.data(), rows.size()}, theme, true,
                             bord::ui::TableSort{-1, false});
        CHECK(row_text(b, 0U).find("\xE2\x96") == std::string::npos);
    }
}

TEST_CASE(table_short_rows_and_cut_cells) {
    const bord::ui::Theme& theme{bord::ui::default_theme()};
    CellBuffer b{make(20U, 4U)};
    Canvas canvas{b};
    const std::vector<TableColumn> cols{columns()};
    const std::vector<Row> rows{Row{"only"}, Row{"longer than six", "9"}, Row{}};
    const ListState s{};
    bord::ui::draw_table(canvas, s, takt::Span<const TableColumn>{cols.data(), cols.size()},
                         takt::Span<const Row>{rows.data(), rows.size()}, theme, false);
    CHECK(row_text(b, 1U) == "only                ");
    CHECK(at(b, 5U, 2U) == U'…');
    CHECK(at(b, 11U, 2U) == U'9');
    CHECK(row_text(b, 3U) == "                    ");
    // Unfocused selection (row 0) uses muted + reverse.
    Style expected{theme.muted};
    expected.attrs = static_cast<std::uint8_t>(expected.attrs | bord::term::attr::kReverse);
    CHECK(style_at(b, 0U, 1U) == expected);
    CHECK(style_at(b, 19U, 1U) == expected);
}

TEST_CASE(table_scrolls_and_draws_scroll_bar) {
    const bord::ui::Theme& theme{bord::ui::default_theme()};
    const std::vector<TableColumn> cols{columns()};
    std::vector<Row> rows{};
    for (int i{0}; i < 10; ++i) {
        rows.push_back(Row{"r" + std::to_string(i), "", ""});
    }
    const takt::Span<const TableColumn> cspan{cols.data(), cols.size()};
    const takt::Span<const Row> rspan{rows.data(), rows.size()};
    {
        CellBuffer b{make(20U, 5U)};  // 4 body rows
        Canvas canvas{b};
        const ListState s{};
        bord::ui::draw_table(canvas, s, cspan, rspan, theme, true);
        CHECK(at(b, 19U, 0U) == U' ');  // header row has no bar
        CHECK(at(b, 19U, 1U) == U'█');
        CHECK(style_at(b, 19U, 1U) == theme.accent);
        CHECK(at(b, 19U, 2U) == U'│');
        CHECK(style_at(b, 19U, 2U) == theme.border);
        CHECK(at(b, 19U, 4U) == U'│');
        CHECK(style_at(b, 18U, 1U) == theme.selection);
    }
    {
        CellBuffer b{make(20U, 5U)};
        Canvas canvas{b};
        ListState s{};
        s.selected = 9U;
        s.clamp(10U, 4U);
        bord::ui::draw_table(canvas, s, cspan, rspan, theme, true);
        CHECK(at(b, 1U, 1U) == U'6');
        CHECK(at(b, 1U, 4U) == U'9');
        CHECK(at(b, 19U, 1U) == U'│');
        CHECK(at(b, 19U, 4U) == U'█');
    }
}

TEST_CASE(table_degenerate_canvases) {
    const bord::ui::Theme& theme{bord::ui::default_theme()};
    const std::vector<TableColumn> cols{columns()};
    const std::vector<Row> rows{Row{"a", "b", "c"}};
    const ListState s{};
    CellBuffer b{make(20U, 1U)};
    Canvas canvas{b};  // header only
    bord::ui::draw_table(canvas, s, takt::Span<const TableColumn>{cols.data(), cols.size()},
                         takt::Span<const Row>{rows.data(), rows.size()}, theme, true);
    CHECK(at(b, 0U, 0U) == U'N');
    Canvas none{b, bord::ui::Rect{0U, 0U, 0U, 0U}};
    bord::ui::draw_table(none, s, takt::Span<const TableColumn>{cols.data(), cols.size()},
                         takt::Span<const Row>{rows.data(), rows.size()}, theme, true);
    bord::ui::draw_table(canvas, s, takt::Span<const TableColumn>{}, takt::Span<const Row>{}, theme, true);
    CHECK(at(b, 0U, 0U) == U' ');
}
