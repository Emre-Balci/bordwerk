#include "test_framework.hpp"

// Tests of bord/term/cell_buffer.hpp.

#include <cstdint>

#include "takt/core/status.hpp"
#include "bord/term/cell_buffer.hpp"

using bord::term::Cell;
using bord::term::CellBuffer;
using bord::term::Color;
using bord::term::Style;

namespace {

Style red_style() noexcept {
    Style s{};
    s.fg = Color::indexed(1U);
    return s;
}

}  // namespace

TEST_CASE(cell_buffer_resize_limits) {
    CellBuffer buf;
    CHECK(buf.columns() == 0U);
    CHECK(buf.cell(0U, 0U) == nullptr);
    CHECK(buf.resize(0U, 0U) == takt::Status::kOk);
    CHECK(buf.resize(10U, 4U) == takt::Status::kOk);
    CHECK(buf.columns() == 10U);
    CHECK(buf.rows() == 4U);
    CHECK(buf.resize(1001U, 4U) == takt::Status::kResourceLimit);
    CHECK(buf.resize(10U, 501U) == takt::Status::kResourceLimit);
    CHECK(buf.columns() == 10U);
    CHECK(buf.resize(1000U, 500U) == takt::Status::kOk);
    CHECK(buf.cell(999U, 499U) != nullptr);
    CHECK(buf.cell(1000U, 0U) == nullptr);
    CHECK(buf.cell(0U, 500U) == nullptr);
    CHECK(*buf.cell(5U, 5U) == Cell{});
}

TEST_CASE(cell_buffer_put_narrow_and_out_of_range) {
    CellBuffer buf;
    REQUIRE(buf.resize(5U, 2U) == takt::Status::kOk);
    CHECK(buf.put(1U, 1U, U'x', red_style()) == 1U);
    CHECK(buf.cell(1U, 1U)->ch == U'x');
    CHECK(buf.cell(1U, 1U)->style == red_style());
    CHECK(buf.put(5U, 0U, U'x', red_style()) == 0U);
    CHECK(buf.put(0U, 2U, U'x', red_style()) == 0U);
    CHECK(buf.put(0U, 0U, char32_t{0x0301U}, red_style()) == 0U);
    CHECK(*buf.cell(0U, 0U) == Cell{});
}

TEST_CASE(cell_buffer_wide_glyphs) {
    CellBuffer buf;
    REQUIRE(buf.resize(4U, 1U) == takt::Status::kOk);
    const char32_t wide{0x4E2DU};
    CHECK(buf.put(1U, 0U, wide, red_style()) == 2U);
    CHECK(buf.cell(1U, 0U)->ch == wide);
    CHECK(buf.cell(1U, 0U)->width == 2U);
    CHECK(buf.cell(2U, 0U)->ch == char32_t{0U});
    CHECK(buf.cell(2U, 0U)->width == 0U);

    // Overwriting the lead blanks the continuation.
    CHECK(buf.put(1U, 0U, U'a', Style{}) == 1U);
    CHECK(buf.cell(2U, 0U)->ch == U' ');
    CHECK(buf.cell(2U, 0U)->width == 1U);

    // Overwriting the continuation blanks the lead.
    CHECK(buf.put(1U, 0U, wide, Style{}) == 2U);
    CHECK(buf.put(2U, 0U, U'b', Style{}) == 1U);
    CHECK(buf.cell(1U, 0U)->ch == U' ');
    CHECK(buf.cell(1U, 0U)->width == 1U);
    CHECK(buf.cell(2U, 0U)->ch == U'b');

    // A wide glyph over the lead of another blanks that glyph's tail.
    CHECK(buf.put(0U, 0U, wide, Style{}) == 2U);
    CHECK(buf.put(2U, 0U, wide, Style{}) == 2U);
    CHECK(buf.put(1U, 0U, wide, Style{}) == 2U);
    CHECK(buf.cell(0U, 0U)->width == 1U);
    CHECK(buf.cell(0U, 0U)->ch == U' ');
    CHECK(buf.cell(1U, 0U)->width == 2U);
    CHECK(buf.cell(2U, 0U)->width == 0U);
    CHECK(buf.cell(3U, 0U)->width == 1U);
    CHECK(buf.cell(3U, 0U)->ch == U' ');

    // In the last column a wide glyph becomes a blank.
    CHECK(buf.put(3U, 0U, wide, red_style()) == 1U);
    CHECK(buf.cell(3U, 0U)->ch == U' ');
    CHECK(buf.cell(3U, 0U)->width == 1U);
}

TEST_CASE(cell_buffer_put_text) {
    CellBuffer buf;
    REQUIRE(buf.resize(6U, 2U) == takt::Status::kOk);
    CHECK(buf.put_text(0U, 0U, "ab\xE4\xB8\xAD" "c", Style{}) == 5U);
    CHECK(buf.cell(2U, 0U)->width == 2U);
    CHECK(buf.cell(4U, 0U)->ch == U'c');
    // Combining mark writes nothing.
    CHECK(buf.put_text(0U, 1U, "e\xCC\x81z", Style{}) == 2U);
    CHECK(buf.cell(1U, 1U)->ch == U'z');
    // Stops at the grid edge.
    CHECK(buf.put_text(4U, 1U, "abcdef", Style{}) == 2U);
    // Stops at max_x.
    CHECK(buf.put_text(0U, 0U, "abcdef", Style{}, 3U) == 3U);
    CHECK(buf.cell(3U, 0U)->ch != U'd');
    // A wide glyph that does not fit before max_x becomes a blank and ends the text.
    CHECK(buf.put_text(0U, 0U, "ab\xE4\xB8\xAD", Style{}, 3U) == 3U);
    CHECK(buf.cell(2U, 0U)->ch == U' ');
    // Out of range, truncated and empty input.
    CHECK(buf.put_text(9U, 0U, "abc", Style{}) == 0U);
    CHECK(buf.put_text(0U, 5U, "abc", Style{}) == 0U);
    CHECK(buf.put_text(0U, 0U, "", Style{}) == 0U);
    CHECK(buf.put_text(0U, 0U, "\xE4\xB8", Style{}) == 0U);
}

// Names that differ only in marks must not look the same: 가 and 고, as macOS writes them.
TEST_CASE(cell_buffer_keeps_marks) {
    CellBuffer one;
    CellBuffer two;
    REQUIRE(one.resize(6U, 1U) == takt::Status::kOk);
    REQUIRE(two.resize(6U, 1U) == takt::Status::kOk);
    CHECK(one.put_text(0U, 0U, "\u1100\u1161.x", Style{}) == 4U);
    CHECK(two.put_text(0U, 0U, "\u1100\u1169.x", Style{}) == 4U);
    CHECK(one.cell(0U, 0U)->marks[0] == U'\u1161');
    CHECK(one.cell(0U, 0U)->marks[1] == 0U);
    CHECK(one.cell(2U, 0U)->marks[0] == 0U);
    CHECK(!(one == two));
    // Copied and written again they stay; another character in the cell has none.
    CHECK(two.put(4U, 0U, *one.cell(0U, 0U)) == 2U);
    CHECK(two.cell(4U, 0U)->marks[0] == U'\u1161');
    CHECK(two.put(4U, 0U, U'a', Style{}) == 1U);
    CHECK(two.cell(4U, 0U)->marks[0] == 0U);
    CHECK(two.put(5U, 0U, *one.cell(0U, 0U)) == 1U);  // no room for a wide one: a blank, without the mark
    CHECK(two.cell(5U, 0U)->marks[0] == 0U);
    // At the very end of the room too; not more than there is place for; and not without a letter before them.
    CHECK(one.put_text(0U, 0U, "\u0301abe\u0301\u0302\u0303\u0304", Style{}, 3U) == 3U);
    CHECK(one.cell(0U, 0U)->ch == U'a');
    CHECK(one.cell(0U, 0U)->marks[0] == 0U);
    CHECK(one.cell(2U, 0U)->ch == U'e');
    CHECK(one.cell(2U, 0U)->marks[2] == U'\u0303');
    one.add_mark(9U, 9U, U'\u0301');  // outside the grid: nothing
}

TEST_CASE(cell_buffer_fill_copy_and_equality) {
    CellBuffer a;
    CellBuffer b;
    REQUIRE(a.resize(4U, 3U) == takt::Status::kOk);
    REQUIRE(b.resize(2U, 2U) == takt::Status::kOk);
    CHECK(a == a);
    CHECK(!(a == b));
    a.fill(U'.', red_style());
    CHECK(a.cell(3U, 2U)->ch == U'.');
    CHECK(a.cell(3U, 2U)->style == red_style());
    CHECK(a.cell(3U, 2U)->width == 1U);
    b.fill(U'#', Style{});
    a.copy_from(b);
    CHECK(a.cell(0U, 0U)->ch == U'#');
    CHECK(a.cell(1U, 1U)->ch == U'#');
    CHECK(a.cell(2U, 0U)->ch == U'.');
    CHECK(a.cell(0U, 2U)->ch == U'.');
    // Copying a larger grid into a smaller one takes the overlap.
    b.copy_from(a);
    CHECK(b.columns() == 2U);
    CHECK(b.cell(1U, 1U)->ch == U'#');
    CellBuffer c;
    REQUIRE(c.resize(2U, 2U) == takt::Status::kOk);
    c.fill(U'#', Style{});
    CHECK(b == c);
    c.put(0U, 0U, U'x', Style{});
    CHECK(!(b == c));
}

TEST_CASE(cell_buffer_copy_does_not_split_wide_glyphs) {
    CellBuffer dst;
    CellBuffer src;
    REQUIRE(dst.resize(4U, 1U) == takt::Status::kOk);
    REQUIRE(src.resize(2U, 1U) == takt::Status::kOk);
    CHECK(dst.put(2U, 0U, char32_t{0x4E2DU}, Style{}) == 2U);  // Occupies columns 2-3.
    CHECK(dst.put(1U, 0U, char32_t{0x4E2DU}, Style{}) == 2U);  // Columns 1-2; 3 stays a blank.
    src.fill(U'a', Style{});
    dst.copy_from(src);
    CHECK(dst.cell(1U, 0U)->ch == U'a');
    CHECK(dst.cell(2U, 0U)->width != 0U);
    CHECK(dst.cell(2U, 0U)->ch == U' ');
}
