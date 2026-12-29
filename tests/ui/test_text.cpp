#include "test_framework.hpp"

// Tests of bord/ui/text.hpp.
#include <string>
#include <vector>

#include "bord/term/cell_buffer.hpp"
#include "bord/ui/text.hpp"

using bord::ui::Align;
using bord::ui::Canvas;
using bord::ui::Rect;

namespace {

std::vector<std::string> wrap(const std::string_view text, const std::uint16_t width, const std::size_t max = 10000U) {
    std::vector<std::string> lines;
    bord::ui::wrap_text(text, width, lines, max);
    return lines;
}

using Lines = std::vector<std::string>;

}  // namespace

TEST_CASE(text_wrap_at_spaces) {
    CHECK(wrap("the quick brown fox", 10U) == (Lines{"the quick", "brown fox"}));
    CHECK(wrap("the quick brown fox", 9U) == (Lines{"the quick", "brown fox"}));
    CHECK(wrap("the quick brown fox", 8U) == (Lines{"the", "quick", "brown", "fox"}));
    CHECK(wrap("short", 10U) == (Lines{"short"}));
    CHECK(wrap("a   b", 10U) == (Lines{"a   b"}));
    CHECK(wrap("a      b", 3U) == (Lines{"a", "b"}));
    CHECK(wrap("", 10U).empty());
}

TEST_CASE(text_wrap_long_words_are_cut) {
    CHECK(wrap("abcdefghij", 4U) == (Lines{"abcd", "efgh", "ij"}));
    CHECK(wrap("xx abcdefghij", 4U) == (Lines{"xx", "abcd", "efgh", "ij"}));
    CHECK(wrap("abcdefg h", 4U) == (Lines{"abcd", "efg", "h"}));
    CHECK(wrap("abc", 1U) == (Lines{"a", "b", "c"}));
}

TEST_CASE(text_wrap_newlines) {
    CHECK(wrap("a\nb", 10U) == (Lines{"a", "b"}));
    CHECK(wrap("a\n\nb", 10U) == (Lines{"a", "", "b"}));
    CHECK(wrap("a\n", 10U) == (Lines{"a"}));
    CHECK(wrap("\n", 10U) == (Lines{""}));
    CHECK(wrap("one two\nthree four", 7U) == (Lines{"one two", "three", "four"}));
    CHECK(wrap("a\r\nb", 10U) == (Lines{"a", "b"}));
}

TEST_CASE(text_wrap_cjk_width_two) {
    // each ideograph is 2 cells wide: 2 per line at width 4 (and 5)
    const std::string han{"\xE4\xB8\xAD\xE6\x96\x87\xE5\xAD\x97"};
    const Lines lines{wrap(han, 4U)};
    REQUIRE(lines.size() == 2U);
    CHECK(lines[0] == "\xE4\xB8\xAD\xE6\x96\x87");
    CHECK(lines[1] == "\xE5\xAD\x97");
    CHECK(wrap(han, 5U).size() == 2U);
    CHECK(wrap(han, 6U).size() == 1U);
    CHECK(wrap("ab \xE4\xB8\xAD", 4U) == (Lines{"ab", "\xE4\xB8\xAD"}));
    // a glyph wider than the width still makes progress
    CHECK(wrap(han, 1U).size() == 3U);
}

TEST_CASE(text_wrap_max_lines_and_width_zero) {
    CHECK(wrap("a b c d e", 1U, 3U) == (Lines{"a", "b", "c"}));
    CHECK(wrap("a\nb\nc", 5U, 2U) == (Lines{"a", "b"}));
    CHECK(wrap("a b", 5U, 0U).empty());
    CHECK(wrap("hello", 0U).empty());
    Lines lines{"keep"};
    bord::ui::wrap_text("x y", 1U, lines, 1U);
    CHECK(lines == (Lines{"keep", "x"}));
}

TEST_CASE(text_fit_text) {
    CHECK(bord::ui::fit_text("hello", 5U) == "hello");
    CHECK(bord::ui::fit_text("hello", 10U) == "hello");
    CHECK(bord::ui::fit_text("hello", 4U) == "hel\xE2\x80\xA6");
    CHECK(bord::ui::fit_text("hello", 1U) == "\xE2\x80\xA6");
    CHECK(bord::ui::fit_text("hello", 0U).empty());
    CHECK(bord::ui::fit_text("", 0U).empty());
    // wide glyphs never straddle the cut
    CHECK(bord::ui::fit_text("\xE4\xB8\xAD\xE6\x96\x87", 4U) == "\xE4\xB8\xAD\xE6\x96\x87");
    CHECK(bord::ui::fit_text("\xE4\xB8\xAD\xE6\x96\x87", 3U) == "\xE4\xB8\xAD\xE2\x80\xA6");
    CHECK(bord::ui::fit_text("\xE4\xB8\xAD\xE6\x96\x87", 2U) == "\xE2\x80\xA6");
    CHECK(bord::ui::fit_text("\xE4\xB8\xAD\xE6\x96\x87", 3U).size() == 6U);
}

TEST_CASE(text_fit_text_keeps_marks_with_their_letters) {
    // Combining marks take no cells: they stay with the last letter shown, and an exact fit is not cut.
    CHECK(bord::ui::fit_text("abe\xCC\x81", 3U) == "abe\xCC\x81");
    CHECK(bord::ui::fit_text("ae\xCC\x81xyz", 3U) == "ae\xCC\x81\xE2\x80\xA6");
}

TEST_CASE(text_fit_text_end) {
    CHECK(bord::ui::fit_text_end("hello", 5U) == "hello");
    CHECK(bord::ui::fit_text_end("hello", 10U) == "hello");
    CHECK(bord::ui::fit_text_end("hello", 4U) == "\xE2\x80\xA6llo");
    CHECK(bord::ui::fit_text_end("hello", 1U) == "\xE2\x80\xA6");
    CHECK(bord::ui::fit_text_end("hello", 0U).empty());
    CHECK(bord::ui::fit_text_end("", 0U).empty());
    CHECK(bord::ui::fit_text_end("/var/log/bord/export.txt", 12U) == "\xE2\x80\xA6/export.txt");
    // wide glyphs never straddle the cut, and a mark whose letter went goes too
    CHECK(bord::ui::fit_text_end("\xE4\xB8\xAD\xE6\x96\x87", 3U) == "\xE2\x80\xA6\xE6\x96\x87");
    CHECK(bord::ui::fit_text_end("\xE4\xB8\xAD\xE6\x96\x87", 2U) == "\xE2\x80\xA6");
    CHECK(bord::ui::fit_text_end("ab\xCC\x81"
                                 "cd",
                                 3U) == "\xE2\x80\xA6"
                                        "cd");
}

TEST_CASE(text_slice_text) {
    const std::string dots{"\xE2\x80\xA6"};
    CHECK(bord::ui::slice_text("0123456789", 0U, 4U) == "012" + dots);  // not moved: as fit_text
    CHECK(bord::ui::slice_text("0123456789", 3U, 4U) == dots + "45" + dots);
    CHECK(bord::ui::slice_text("0123456789", 6U, 4U) == dots + "789");   // the end is in the view: not cut there
    CHECK(bord::ui::slice_text("0123456789", 6U, 9U) == dots + "789");
    CHECK(bord::ui::slice_text("0123456789", 9U, 4U) == dots);           // all of it is before the view
    CHECK(bord::ui::slice_text("0123456789", 50U, 4U) == dots);
    CHECK(bord::ui::slice_text("", 5U, 4U).empty());                     // nothing is left out of an empty line
    CHECK(bord::ui::slice_text("0123456789", 3U, 1U) == dots);
    CHECK(bord::ui::slice_text("0123456789", 3U, 0U).empty());
    // Six cells of wide letters: one that the view's start cuts leaves a blank, so what follows stands where it is.
    const std::string wide{"\xE4\xB8\xAD\xE6\x96\x87\xE5\xAD\x97"};
    CHECK(bord::ui::slice_text(wide, 1U, 4U) == dots + "\xE6\x96\x87" + dots);
    CHECK(bord::ui::slice_text(wide, 2U, 4U) == dots + " \xE5\xAD\x97");
    CHECK(bord::ui::slice_text(wide, 2U, 2U) == dots + " ");
}

TEST_CASE(text_draw_paragraph_scrolls_and_counts) {
    bord::term::CellBuffer b;
    REQUIRE(b.resize(6U, 3U) == takt::Status::kOk);
    Canvas c{b};
    const std::string text{"aa bb cc dd ee ff"};
    // width 6: "aa bb", "cc dd", "ee ff"
    CHECK(bord::ui::draw_paragraph(c, text, bord::term::Style{}, Align::kLeft) == 3U);
    CHECK(b.cell(0U, 0U)->ch == U'a');
    CHECK(b.cell(0U, 2U)->ch == U'e');
    CHECK(bord::ui::draw_paragraph(c, text, bord::term::Style{}, Align::kLeft, 2U) == 3U);
    CHECK(b.cell(0U, 0U)->ch == U'e');
    // later rows keep what was drawn before (the caller clears), but a past-the-end start draws nothing
    bord::term::CellBuffer b2;
    REQUIRE(b2.resize(6U, 2U) == takt::Status::kOk);
    Canvas c2{b2};
    CHECK(bord::ui::draw_paragraph(c2, text, bord::term::Style{}, Align::kLeft, 9U) == 3U);
    CHECK(b2.cell(0U, 0U)->ch == U' ');
    // right alignment
    CHECK(bord::ui::draw_paragraph(c2, "ab", bord::term::Style{}, Align::kRight) == 1U);
    CHECK(b2.cell(4U, 0U)->ch == U'a');
    CHECK(b2.cell(5U, 0U)->ch == U'b');
    // a zero-width canvas wraps to nothing
    Canvas none{b2, Rect{0U, 0U, 0U, 0U}};
    CHECK(bord::ui::draw_paragraph(none, text, bord::term::Style{}) == 0U);
}
