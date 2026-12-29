#include <array>
#include <limits>

#include "bord/ui/chart.hpp"
#include "test_framework.hpp"

// Tests of bord/ui/chart.hpp.

namespace {

using bord::term::Cell;
using bord::term::CellBuffer;
using bord::term::Color;
using bord::term::Style;
using bord::ui::Canvas;

Style fg(const std::uint8_t i) noexcept {
    Style s{};
    s.fg = Color::indexed(i);
    return s;
}

CellBuffer make(const std::uint16_t w, const std::uint16_t h) {
    CellBuffer b;
    CHECK(b.resize(w, h) == takt::Status::kOk);
    return b;
}

char32_t at(const CellBuffer& b, const std::uint16_t x, const std::uint16_t y) noexcept {
    const Cell* c{b.cell(x, y)};
    return (c != nullptr) ? c->ch : U'?';
}

const Cell& cell(const CellBuffer& b, const std::uint16_t x, const std::uint16_t y) noexcept {
    static const Cell blank{};
    const Cell* c{b.cell(x, y)};
    return (c != nullptr) ? *c : blank;
}

}  // namespace

TEST_CASE(gauge_empty_half_and_full) {
    CellBuffer b{make(8U, 1U)};
    Canvas c{b};
    bord::ui::draw_gauge(c, 0U, 0.0F, {}, fg(2U), fg(8U));
    for (std::uint16_t x{0U}; x < 8U; ++x) {
        CHECK(at(b, x, 0U) == U' ');
        CHECK(cell(b, x, 0U).style == fg(8U));
    }
    bord::ui::draw_gauge(c, 0U, 0.5F, {}, fg(2U), fg(8U));
    for (std::uint16_t x{0U}; x < 4U; ++x) {
        CHECK(at(b, x, 0U) == U'█');
        CHECK(cell(b, x, 0U).style == fg(2U));
    }
    CHECK(at(b, 4U, 0U) == U' ');
    bord::ui::draw_gauge(c, 0U, 1.0F, {}, fg(2U), fg(8U));
    for (std::uint16_t x{0U}; x < 8U; ++x) {
        CHECK(at(b, x, 0U) == U'█');
    }
}

TEST_CASE(gauge_clamps_and_nan_is_zero) {
    CellBuffer b{make(4U, 1U)};
    Canvas c{b};
    bord::ui::draw_gauge(c, 0U, 5.0F, {}, fg(2U), fg(8U));
    CHECK(at(b, 3U, 0U) == U'█');
    bord::ui::draw_gauge(c, 0U, -1.0F, {}, fg(2U), fg(8U));
    CHECK(at(b, 0U, 0U) == U' ');
    bord::ui::draw_gauge(c, 0U, 1.0F, {}, fg(2U), fg(8U));
    bord::ui::draw_gauge(c, 0U, std::numeric_limits<float>::quiet_NaN(), {}, fg(2U), fg(8U));
    CHECK(at(b, 0U, 0U) == U' ');
}

TEST_CASE(gauge_eighth_precision) {
    // 4 cells = 32 eighths; 0.28125 = 9 eighths: one full cell and a one-eighth cell.
    CellBuffer b{make(4U, 1U)};
    Canvas c{b};
    bord::ui::draw_gauge(c, 0U, 0.28125F, {}, fg(2U), fg(8U));
    CHECK(at(b, 0U, 0U) == U'█');
    CHECK(at(b, 1U, 0U) == U'▏');
    CHECK(at(b, 2U, 0U) == U' ');
    bord::ui::draw_gauge(c, 0U, 0.4375F, {}, fg(2U), fg(8U));  // 14 eighths: 1 full + 6/8
    CHECK(at(b, 1U, 0U) == U'▊');
}

TEST_CASE(gauge_label_is_centred_with_reverse_on_the_filled_part) {
    CellBuffer b{make(10U, 1U)};
    Canvas c{b};
    bord::ui::draw_gauge(c, 0U, 0.5F, "ab", fg(2U), fg(8U));
    CHECK(at(b, 4U, 0U) == U'a');
    CHECK(at(b, 5U, 0U) == U'b');
    CHECK((cell(b, 4U, 0U).style.attrs & bord::term::attr::kReverse) != 0U);
    CHECK(cell(b, 4U, 0U).style.fg == Color::indexed(2U));
    CHECK((cell(b, 5U, 0U).style.attrs & bord::term::attr::kReverse) == 0U);
    CHECK(cell(b, 5U, 0U).style.fg == Color::indexed(8U));
}

TEST_CASE(gauge_label_keeps_marks) {
    CellBuffer b{make(6U, 1U)};
    Canvas c{b};
    bord::ui::draw_gauge(c, 0U, 0.5F, "e\u0301x", fg(2U), fg(8U));
    CHECK(at(b, 2U, 0U) == U'e');
    CHECK(cell(b, 2U, 0U).marks[0] == U'\u0301');
    CHECK(at(b, 3U, 0U) == U'x');
}

TEST_CASE(gauge_outside_the_canvas_is_ignored) {
    CellBuffer b{make(4U, 1U)};
    Canvas c{b};
    bord::ui::draw_gauge(c, 3U, 1.0F, {}, fg(2U), fg(8U));
    CHECK(at(b, 0U, 0U) == U' ');
}

TEST_CASE(sparkline_scales_and_clamps) {
    CellBuffer b{make(5U, 1U)};
    Canvas c{b};
    const std::array<float, 5U> v{0.0F, 0.5F, 1.0F, -3.0F, 9.0F};
    bord::ui::draw_sparkline(c, 0U, takt::Span<const float>{v.data(), v.size()}, 0.0F, 1.0F, fg(3U));
    CHECK(at(b, 0U, 0U) == U'▁');
    CHECK(at(b, 1U, 0U) == U'▅');  // 0.5 * 7 = 3.5 rounds to even: 4
    CHECK(at(b, 2U, 0U) == U'█');
    CHECK(at(b, 3U, 0U) == U'▁');
    CHECK(at(b, 4U, 0U) == U'█');
    CHECK(cell(b, 2U, 0U).style == fg(3U));
}

TEST_CASE(sparkline_auto_range_when_max_not_above_min) {
    CellBuffer b{make(3U, 1U)};
    Canvas c{b};
    const std::array<float, 3U> v{10.0F, 15.0F, 20.0F};
    bord::ui::draw_sparkline(c, 0U, takt::Span<const float>{v.data(), v.size()}, 1.0F, 1.0F, fg(3U));
    CHECK(at(b, 0U, 0U) == U'▁');
    CHECK(at(b, 2U, 0U) == U'█');
    const std::array<float, 2U> same{4.0F, 4.0F};
    bord::ui::draw_sparkline(c, 0U, takt::Span<const float>{same.data(), same.size()}, 0.0F, 0.0F, fg(3U));
    CHECK(at(b, 1U, 0U) == U'▁');
    CHECK(at(b, 2U, 0U) == U'▁');
}

TEST_CASE(sparkline_nan_is_blank_and_values_are_right_aligned) {
    CellBuffer b{make(6U, 1U)};
    Canvas c{b};
    const std::array<float, 3U> v{0.0F, std::numeric_limits<float>::quiet_NaN(), 1.0F};
    bord::ui::draw_sparkline(c, 0U, takt::Span<const float>{v.data(), v.size()}, 0.0F, 1.0F, fg(3U));
    CHECK(at(b, 2U, 0U) == U' ');
    CHECK(at(b, 3U, 0U) == U'▁');
    CHECK(at(b, 4U, 0U) == U' ');
    CHECK(at(b, 5U, 0U) == U'█');
}

TEST_CASE(sparkline_shows_the_last_values_when_too_many) {
    CellBuffer b{make(2U, 1U)};
    Canvas c{b};
    const std::array<float, 4U> v{1.0F, 1.0F, 0.0F, 1.0F};
    bord::ui::draw_sparkline(c, 0U, takt::Span<const float>{v.data(), v.size()}, 0.0F, 1.0F, fg(3U));
    CHECK(at(b, 0U, 0U) == U'▁');
    CHECK(at(b, 1U, 0U) == U'█');
}

TEST_CASE(bars_heights_and_partial_top) {
    CellBuffer b{make(5U, 2U)};
    Canvas c{b};
    const std::array<float, 2U> v{1.0F, 0.75F};
    bord::ui::draw_bars(c, takt::Span<const float>{v.data(), v.size()}, {}, 1.0F, 2U, fg(4U), fg(5U));
    // First bar: both rows full, two cells wide.
    for (std::uint16_t y{0U}; y < 2U; ++y) {
        CHECK(at(b, 0U, y) == U'█');
        CHECK(at(b, 1U, y) == U'█');
        CHECK(at(b, 2U, y) == U' ');
    }
    // Second bar: 0.75 of 16 eighths = 12: bottom full, top half (▄).
    CHECK(at(b, 3U, 1U) == U'█');
    CHECK(at(b, 3U, 0U) == U'▄');
    CHECK(at(b, 4U, 0U) == U'▄');
    CHECK(cell(b, 3U, 1U).style == fg(4U));
}

TEST_CASE(bars_default_max_is_the_largest_value) {
    CellBuffer b{make(3U, 1U)};
    Canvas c{b};
    const std::array<float, 2U> v{2.0F, 1.0F};
    bord::ui::draw_bars(c, takt::Span<const float>{v.data(), v.size()}, {}, 0.0F, 1U, fg(4U), fg(5U));
    CHECK(at(b, 0U, 0U) == U'█');
    CHECK(at(b, 2U, 0U) == U'▄');
}

TEST_CASE(bars_labels_sit_on_the_bottom_row_and_are_cut) {
    CellBuffer b{make(8U, 3U)};
    Canvas c{b};
    const std::array<float, 2U> v{1.0F, 1.0F};
    const std::array<std::string_view, 2U> labels{"ab", "xyz"};
    bord::ui::draw_bars(c, takt::Span<const float>{v.data(), v.size()},
                        takt::Span<const std::string_view>{labels.data(), labels.size()}, 1.0F, 2U, fg(4U),
                        fg(5U));
    CHECK(at(b, 0U, 2U) == U'a');
    CHECK(at(b, 1U, 2U) == U'b');
    CHECK(cell(b, 0U, 2U).style == fg(5U));
    CHECK(at(b, 3U, 2U) == U'x');
    CHECK(at(b, 4U, 2U) == U'y');
    CHECK(at(b, 5U, 2U) == U' ');
    // The bars use the rows above the labels only.
    CHECK(at(b, 0U, 0U) == U'█');
    CHECK(at(b, 0U, 1U) == U'█');
}

TEST_CASE(bars_beyond_the_width_are_dropped) {
    CellBuffer b{make(3U, 1U)};
    Canvas c{b};
    const std::array<float, 3U> v{1.0F, 1.0F, 1.0F};
    bord::ui::draw_bars(c, takt::Span<const float>{v.data(), v.size()}, {}, 1.0F, 2U, fg(4U), fg(5U));
    CHECK(at(b, 1U, 0U) == U'█');
    CHECK(at(b, 2U, 0U) == U' ');
}
