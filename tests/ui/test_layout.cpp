#include "test_framework.hpp"

// Tests of bord/ui/layout.hpp.
#include <array>

#include "bord/ui/layout.hpp"

using bord::ui::Constraint;
using bord::ui::Rect;

TEST_CASE(layout_fixed_flex_percent_rows) {
    const Rect area{1U, 2U, 7U, 20U};
    const std::array<Constraint, 3> cs{Constraint::fixed(3U), Constraint::percent(50U), Constraint::flex()};
    std::array<Rect, 3> out{};
    bord::ui::split_rows(area, cs, out);
    CHECK(out[0] == (Rect{1U, 2U, 7U, 3U}));
    CHECK(out[1] == (Rect{1U, 5U, 7U, 10U}));
    CHECK(out[2] == (Rect{1U, 15U, 7U, 7U}));
}

TEST_CASE(layout_columns_gap_and_flex_remainder) {
    const Rect area{0U, 0U, 20U, 4U};
    const std::array<Constraint, 3> cs{Constraint::flex(1U), Constraint::flex(1U), Constraint::flex(1U)};
    std::array<Rect, 3> out{};
    bord::ui::split_columns(area, cs, out, 1U);
    // 18 cells after the gaps: 6 each
    CHECK(out[0] == (Rect{0U, 0U, 6U, 4U}));
    CHECK(out[1] == (Rect{7U, 0U, 6U, 4U}));
    CHECK(out[2] == (Rect{14U, 0U, 6U, 4U}));
    // 17 cells shared 1:1:1 -> 5, 5 and the remainder 7 to the last
    bord::ui::split_columns(Rect{0U, 0U, 19U, 1U}, cs, out, 1U);
    CHECK(out[0].width == 5U);
    CHECK(out[1].width == 5U);
    CHECK(out[2].width == 7U);
    CHECK(out[2].x == 12U);
}

TEST_CASE(layout_flex_weights_and_fixed_only) {
    std::array<Rect, 2> out{};
    const std::array<Constraint, 2> weights{Constraint::flex(1U), Constraint::flex(3U)};
    bord::ui::split_columns(Rect{0U, 0U, 10U, 1U}, weights, out);
    CHECK(out[0].width == 2U);
    CHECK(out[1].width == 8U);
    CHECK(out[1].x == 2U);
    // with no flex part the unused cells stay at the end
    const std::array<Constraint, 2> fixed{Constraint::fixed(2U), Constraint::fixed(3U)};
    bord::ui::split_rows(Rect{0U, 0U, 1U, 10U}, fixed, out);
    CHECK(out[0] == (Rect{0U, 0U, 1U, 2U}));
    CHECK(out[1] == (Rect{0U, 2U, 1U, 3U}));
}

TEST_CASE(layout_too_small_leaves_trailing_empties) {
    const std::array<Constraint, 4> cs{Constraint::fixed(3U), Constraint::fixed(4U), Constraint::flex(),
                                       Constraint::fixed(2U)};
    std::array<Rect, 4> out{};
    bord::ui::split_rows(Rect{0U, 0U, 5U, 5U}, cs, out);
    CHECK(out[0] == (Rect{0U, 0U, 5U, 3U}));
    CHECK(out[1] == (Rect{0U, 3U, 5U, 2U}));
    CHECK(out[2].empty());
    CHECK(out[3].empty());
    CHECK(out[2].y == 5U);
    // an empty area gives only empties
    bord::ui::split_columns(Rect{0U, 0U, 0U, 5U}, cs, out);
    for (const Rect& r : out) {
        CHECK(r.empty());
    }
    // gaps larger than the area
    bord::ui::split_columns(Rect{0U, 0U, 3U, 1U}, cs, out, 5U);
    for (const Rect& r : out) {
        CHECK(r.empty());
    }
}

TEST_CASE(layout_percent_is_of_what_the_gaps_leave) {
    const std::array<Constraint, 2> cs{Constraint::percent(25U), Constraint::percent(100U)};
    std::array<Rect, 2> out{};
    bord::ui::split_columns(Rect{0U, 0U, 22U, 1U}, cs, out, 2U);
    CHECK(out[0].width == 5U);
    CHECK(out[1].width == 15U);
    CHECK(out[1].x == 7U);
}

TEST_CASE(layout_centered_clamps) {
    const Rect outer{10U, 4U, 20U, 10U};
    CHECK(bord::ui::centered(outer, 10U, 4U) == (Rect{15U, 7U, 10U, 4U}));
    CHECK(bord::ui::centered(outer, 11U, 3U) == (Rect{14U, 7U, 11U, 3U}));
    CHECK(bord::ui::centered(outer, 100U, 100U) == outer);
    CHECK(bord::ui::centered(outer, 0U, 0U).empty());
}
