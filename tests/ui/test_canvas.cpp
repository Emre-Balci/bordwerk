#include <array>

#include "bord/ui/canvas.hpp"
#include "test_framework.hpp"

// Tests of bord/ui/canvas.hpp.

TEST_CASE(rect_contains_its_cells_only) {
    const bord::ui::Rect r{2U, 3U, 4U, 5U};
    CHECK(r.contains(2U, 3U));
    CHECK(r.contains(5U, 7U));
    CHECK(!r.contains(6U, 3U));
    CHECK(!r.contains(1U, 3U));
    CHECK(!(bord::ui::Rect{}.contains(0U, 0U)));
}

namespace {

using bord::term::Cell;
using bord::term::CellBuffer;
using bord::term::Color;
using bord::term::Style;
using bord::ui::Align;
using bord::ui::BoxStyle;
using bord::ui::Canvas;
using bord::ui::Rect;

Style red() noexcept {
    Style s{};
    s.fg = Color::indexed(1U);
    return s;
}

Style blue() noexcept {
    Style s{};
    s.fg = Color::indexed(4U);
    return s;
}

char32_t at(const CellBuffer& b, const std::uint16_t x, const std::uint16_t y) noexcept {
    const Cell* c{b.cell(x, y)};
    return (c != nullptr) ? c->ch : U'?';
}

CellBuffer make(const std::uint16_t w, const std::uint16_t h) {
    CellBuffer b;
    CHECK(b.resize(w, h) == takt::Status::kOk);
    return b;
}

}  // namespace

TEST_CASE(rect_inset_and_intersect) {
    const Rect r{2U, 3U, 10U, 6U};
    CHECK(r.inset(1U) == (Rect{3U, 4U, 8U, 4U}));
    CHECK(r.inset(0U) == r);
    CHECK(r.inset(3U).empty());
    CHECK(r.inset(100U).empty());
    CHECK(r.intersect(Rect{5U, 0U, 3U, 5U}) == (Rect{5U, 3U, 3U, 2U}));
    CHECK(r.intersect(Rect{12U, 3U, 3U, 3U}).empty());
    CHECK(r.intersect(Rect{12U, 3U, 3U, 3U}) == Rect{});
    CHECK(r.intersect(Rect{0U, 0U, 100U, 100U}) == r);
}

TEST_CASE(canvas_clips_on_every_side) {
    CellBuffer b{make(10U, 6U)};
    Canvas c{b, Rect{2U, 2U, 4U, 2U}};
    CHECK(c.width() == 4U);
    CHECK(c.put(0U, 0U, U'a', red()) == 1U);
    CHECK(c.put(3U, 1U, U'b', red()) == 1U);
    CHECK(c.put(4U, 0U, U'c', red()) == 0U);
    CHECK(c.put(0U, 2U, U'd', red()) == 0U);
    CHECK(at(b, 2U, 2U) == U'a');
    CHECK(at(b, 5U, 3U) == U'b');
    CHECK(at(b, 6U, 2U) == U' ');
    CHECK(at(b, 2U, 4U) == U' ');
    // text is cut on the right, and starts inside only
    CHECK(c.text(2U, 0U, "wxyz", blue()) == 2U);
    CHECK(at(b, 4U, 2U) == U'w');
    CHECK(at(b, 5U, 2U) == U'x');
    CHECK(at(b, 6U, 2U) == U' ');
    CHECK(c.text(9U, 0U, "q", blue()) == 0U);
    // the area is clipped to the buffer
    const Canvas big{b, Rect{8U, 4U, 50U, 50U}};
    CHECK(big.width() == 2U);
    CHECK(big.height() == 2U);
    const Canvas none{b, Rect{20U, 20U, 3U, 3U}};
    CHECK(none.width() == 0U);
    CHECK(none.height() == 0U);
}

TEST_CASE(canvas_sub_of_sub) {
    CellBuffer b{make(20U, 10U)};
    const Canvas c{b};
    const Canvas s1{c.sub(Rect{2U, 1U, 10U, 6U})};
    Canvas s2{s1.sub(Rect{3U, 2U, 20U, 20U})};
    CHECK(s2.area() == (Rect{5U, 3U, 7U, 4U}));
    CHECK(s2.bounds() == (Rect{0U, 0U, 7U, 4U}));
    CHECK(s2.put(0U, 0U, U'x', red()) == 1U);
    CHECK(at(b, 5U, 3U) == U'x');
    CHECK(s2.put(7U, 0U, U'y', red()) == 0U);
    const Canvas gone{s1.sub(Rect{50U, 50U, 2U, 2U})};
    CHECK(gone.width() == 0U);
    CHECK(gone.height() == 0U);
}

TEST_CASE(canvas_wide_glyph_at_right_edge) {
    CellBuffer b{make(6U, 1U)};
    Canvas c{b, Rect{0U, 0U, 4U, 1U}};
    CHECK(c.put(2U, 0U, U'中', red()) == 2U);
    CHECK(b.cell(3U, 0U)->width == 0U);
    // A wide glyph in the canvas's last column does not spill into the buffer beyond it.
    CHECK(c.put(3U, 0U, U'中', red()) == 1U);
    CHECK(at(b, 3U, 0U) == U' ');
    CHECK(at(b, 4U, 0U) == U' ');
    // text stops before a wide glyph that does not fit
    CHECK(c.text(0U, 0U,
                 "ab\xE4\xB8\xAD"
                 "c",
                 red()) == 4U);
    CHECK(c.text(1U, 0U, "ab\xE4\xB8\xAD", red()) == 2U);
    CHECK(c.text(2U, 0U, "a\xE4\xB8\xAD", red()) == 1U);
    CHECK(at(b, 3U, 0U) == U' ');
}

TEST_CASE(canvas_text_and_restyle_keep_marks) {
    CellBuffer b;
    REQUIRE(b.resize(8U, 2U) == takt::Status::kOk);
    const Canvas whole{b};
    Canvas c{whole.sub(Rect{1U, 1U, 4U, 1U})};
    CHECK(c.text(0U, 0U, "\u0E19\u0E49e\u0301\u200Dxy\u0301z", red()) == 4U);
    CHECK(b.cell(1U, 1U)->marks[0] == U'\u0E49');
    CHECK(b.cell(2U, 1U)->marks[0] == U'\u0301');
    CHECK(b.cell(2U, 1U)->marks[1] == 0U);  // a joiner is none
    CHECK(b.cell(4U, 1U)->marks[0] == U'\u0301');  // that of the last letter which fits
    c.restyle(c.bounds(), blue());
    CHECK(b.cell(1U, 1U)->marks[0] == U'\u0E49');
    CHECK(b.cell(1U, 1U)->style == blue());
}

TEST_CASE(canvas_text_aligned) {
    CellBuffer b{make(10U, 5U)};
    Canvas c{b};
    c.text_aligned(0U, "abc", red(), Align::kLeft);
    c.text_aligned(1U, "abc", red(), Align::kCenter);
    c.text_aligned(2U, "abc", red(), Align::kRight);
    CHECK(at(b, 0U, 0U) == U'a');
    CHECK(at(b, 3U, 1U) == U'a');
    CHECK(at(b, 5U, 1U) == U'c');
    CHECK(at(b, 7U, 2U) == U'a');
    CHECK(at(b, 9U, 2U) == U'c');
    // too wide: cut with an ellipsis, for every alignment
    c.text_aligned(3U, "abcdefghijklmnop", red(), Align::kRight);
    CHECK(at(b, 0U, 3U) == U'a');
    CHECK(at(b, 8U, 3U) == U'i');
    CHECK(at(b, 9U, 3U) == U'…');
    c.text_aligned(4U, "0123456789", red(), Align::kCenter);
    CHECK(at(b, 9U, 4U) == U'9');
    Canvas narrow{b, Rect{0U, 0U, 1U, 1U}};
    narrow.text_aligned(0U, "xyz", red(), Align::kLeft);
    CHECK(at(b, 0U, 0U) == U'…');
}

TEST_CASE(canvas_fill_restyle_keep_glyphs) {
    CellBuffer b{make(6U, 3U)};
    Canvas c{b};
    c.fill(red(), U'.');
    CHECK(at(b, 5U, 2U) == U'.');
    c.text(0U, 0U, "ab", red());
    c.put(2U, 0U, U'中', red());
    c.restyle(Rect{0U, 0U, 6U, 1U}, blue());
    CHECK(at(b, 0U, 0U) == U'a');
    CHECK(b.cell(1U, 0U)->style == blue());
    CHECK(at(b, 2U, 0U) == U'中');
    CHECK(b.cell(2U, 0U)->width == 2U);
    CHECK(b.cell(3U, 0U)->width == 0U);
    CHECK(b.cell(3U, 0U)->style == blue());
    CHECK(b.cell(5U, 0U)->style == blue());
    CHECK(b.cell(5U, 1U)->style == red());
    // fill_rect clips and replaces glyphs
    c.fill_rect(Rect{4U, 1U, 10U, 10U}, blue(), U'#');
    CHECK(at(b, 4U, 1U) == U'#');
    CHECK(at(b, 5U, 2U) == U'#');
    CHECK(at(b, 3U, 1U) == U'.');
    c.restyle(Rect{50U, 50U, 1U, 1U}, blue());
}

TEST_CASE(canvas_hline_vline_clipping) {
    CellBuffer b{make(6U, 4U)};
    Canvas c{b, Rect{1U, 1U, 4U, 2U}};
    c.hline(2U, 0U, 100U, U'-', red());
    CHECK(at(b, 3U, 1U) == U'-');
    CHECK(at(b, 4U, 1U) == U'-');
    CHECK(at(b, 5U, 1U) == U' ');
    CHECK(at(b, 2U, 1U) == U' ');
    c.hline(0U, 5U, 3U, U'=', red());
    c.vline(0U, 1U, 100U, U'|', red());
    CHECK(at(b, 1U, 2U) == U'|');
    CHECK(at(b, 1U, 3U) == U' ');
    CHECK(at(b, 1U, 1U) == U' ');
    c.vline(9U, 0U, 3U, U'|', red());
    c.hline(0U, 0U, 0U, U'x', red());
    CHECK(at(b, 1U, 1U) == U' ');
}

TEST_CASE(canvas_box_styles) {
    struct Expect {
        BoxStyle style;
        char32_t tl, tr, bl, br, h, v;
    };
    const std::array<Expect, 5> cases{{
        {BoxStyle::kSingle, U'┌', U'┐', U'└', U'┘', U'─', U'│'},
        {BoxStyle::kDouble, U'╔', U'╗', U'╚', U'╝', U'═', U'║'},
        {BoxStyle::kRounded, U'╭', U'╮', U'╰', U'╯', U'─', U'│'},
        {BoxStyle::kHeavy, U'┏', U'┓', U'┗', U'┛', U'━', U'┃'},
        {BoxStyle::kAscii, U'+', U'+', U'+', U'+', U'-', U'|'},
    }};
    for (const Expect& e : cases) {
        CellBuffer b{make(8U, 5U)};
        Canvas c{b};
        c.box(Rect{1U, 1U, 6U, 4U}, e.style, red());
        CHECK(at(b, 1U, 1U) == e.tl);
        CHECK(at(b, 6U, 1U) == e.tr);
        CHECK(at(b, 1U, 4U) == e.bl);
        CHECK(at(b, 6U, 4U) == e.br);
        CHECK(at(b, 3U, 1U) == e.h);
        CHECK(at(b, 3U, 4U) == e.h);
        CHECK(at(b, 1U, 2U) == e.v);
        CHECK(at(b, 6U, 3U) == e.v);
        CHECK(at(b, 3U, 2U) == U' ');
    }
}

TEST_CASE(canvas_box_title_and_degenerate) {
    CellBuffer b{make(12U, 4U)};
    Canvas c{b};
    c.box(Rect{0U, 0U, 12U, 3U}, BoxStyle::kSingle, red(), "Hi");
    CHECK(at(b, 1U, 0U) == U'─');
    CHECK(at(b, 2U, 0U) == U' ');
    CHECK(at(b, 3U, 0U) == U'H');
    CHECK(at(b, 4U, 0U) == U'i');
    CHECK(at(b, 5U, 0U) == U' ');
    CHECK(at(b, 6U, 0U) == U'─');
    CellBuffer b2{make(10U, 3U)};
    Canvas c2{b2};
    c2.box(Rect{0U, 0U, 10U, 3U}, BoxStyle::kDouble, red(), "LongTitleHere");
    CHECK(at(b2, 9U, 0U) == U'╗');
    CHECK(at(b2, 8U, 0U) == U'…');
    CHECK(at(b2, 2U, 0U) == U' ');
    CHECK(at(b2, 3U, 0U) == U'L');
    // too small: nothing
    CellBuffer b3{make(4U, 4U)};
    Canvas c3{b3};
    c3.box(Rect{0U, 0U, 1U, 4U}, BoxStyle::kSingle, red());
    c3.box(Rect{0U, 0U, 4U, 1U}, BoxStyle::kSingle, red());
    CHECK(at(b3, 0U, 0U) == U' ');
    // 2x2 box, and clipped partly outside
    c3.box(Rect{0U, 0U, 2U, 2U}, BoxStyle::kAscii, red());
    CHECK(at(b3, 1U, 1U) == U'+');
    c3.box(Rect{2U, 2U, 6U, 6U}, BoxStyle::kAscii, red(), "t");
    CHECK(at(b3, 2U, 2U) == U'+');
    CHECK(at(b3, 3U, 2U) == U'-');
}
