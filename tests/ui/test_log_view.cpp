#include <string>
#include <vector>

#include "bord/term/cell_buffer.hpp"
#include "bord/term/utf8.hpp"
#include "bord/ui/canvas.hpp"
#include "bord/ui/log_view.hpp"
#include "test_framework.hpp"

// Tests of bord/ui/log_view.hpp.

namespace {

using bord::term::CellBuffer;
using bord::term::Event;
using bord::term::Key;
using bord::term::MouseAction;
using bord::term::Style;
using bord::ui::Canvas;
using bord::ui::LogState;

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
        bord::term::append_utf8(at(b, x, y), s);
    }
    return s;
}

std::vector<std::string> numbered(const std::size_t n) {
    std::vector<std::string> lines{};
    for (std::size_t i{0U}; i < n; ++i) {
        lines.push_back("line" + std::to_string(i));
    }
    return lines;
}

Event wheel(const MouseAction a) {
    Event e{};
    e.type = bord::term::EventType::kMouse;
    e.mouse_action = a;
    return e;
}

}  // namespace

TEST_CASE(log_draw_following_shows_the_last_lines) {
    const bord::ui::Theme& theme{bord::ui::default_theme()};
    CellBuffer b{make(10U, 3U)};
    Canvas canvas{b};
    const std::vector<std::string> lines{numbered(8U)};
    LogState s{};
    bord::ui::draw_log(canvas, s, takt::Span<const std::string>{lines.data(), lines.size()}, theme);
    CHECK(row_text(b, 0U) == "line5     ");
    CHECK(row_text(b, 2U) == "line7     ");
    CHECK(style_at(b, 0U, 0U) == theme.text);
}

TEST_CASE(log_draw_scrolled_shows_more_marker) {
    const bord::ui::Theme& theme{bord::ui::default_theme()};
    CellBuffer b{make(10U, 3U)};
    Canvas canvas{b};
    const std::vector<std::string> lines{numbered(8U)};
    LogState s{};
    s.follow = false;
    s.offset = 2U;
    bord::ui::draw_log(canvas, s, takt::Span<const std::string>{lines.data(), lines.size()}, theme);
    CHECK(row_text(b, 0U) == "line2     ");
    CHECK(row_text(b, 1U) == "line3     ");
    CHECK(row_text(b, 2U) == "line\xE2\x86\x93 more");  // the marker overwrites the end of the line
    CHECK(style_at(b, 4U, 2U) == theme.accent);
}

TEST_CASE(log_draw_marker_position_and_absence) {
    const bord::ui::Theme& theme{bord::ui::default_theme()};
    const std::vector<std::string> lines{numbered(8U)};
    const takt::Span<const std::string> span{lines.data(), lines.size()};
    {
        CellBuffer b{make(12U, 3U)};
        Canvas canvas{b};
        LogState s{};
        s.follow = false;
        s.offset = 0U;
        bord::ui::draw_log(canvas, s, span, theme);
        CHECK(at(b, 6U, 2U) == U'↓');
        CHECK(at(b, 11U, 2U) == U'e');
        CHECK(style_at(b, 6U, 2U) == theme.accent);
    }
    {
        // Scrolled to the very end: no marker.
        CellBuffer b{make(12U, 3U)};
        Canvas canvas{b};
        LogState s{};
        s.follow = false;
        s.offset = 5U;
        bord::ui::draw_log(canvas, s, span, theme);
        CHECK(row_text(b, 2U) == "line7       ");
        // An offset beyond the end is clamped.
        s.offset = 100U;
        CellBuffer b2{make(12U, 3U)};
        Canvas canvas2{b2};
        bord::ui::draw_log(canvas2, s, span, theme);
        CHECK(row_text(b2, 0U) == "line5       ");
    }
    {
        // Following never shows the marker.
        CellBuffer b{make(12U, 3U)};
        Canvas canvas{b};
        LogState s{};
        bord::ui::draw_log(canvas, s, span, theme);
        CHECK(at(b, 6U, 2U) != U'↓');
    }
}

TEST_CASE(log_draw_error_and_warning_colours) {
    const bord::ui::Theme& theme{bord::ui::default_theme()};
    CellBuffer b{make(40U, 8U)};
    Canvas canvas{b};
    const std::vector<std::string> lines{
        "error: disk full",   "WARNING low memory", "[12:00:01] Error again", "[ts] warning x",
        "an error inside",    "[unclosed error",    "info ok",                "errand"};
    LogState s{};
    bord::ui::draw_log(canvas, s, takt::Span<const std::string>{lines.data(), lines.size()}, theme);
    CHECK(style_at(b, 0U, 0U) == theme.bad);
    CHECK(style_at(b, 0U, 1U) == theme.warn);
    CHECK(style_at(b, 0U, 2U) == theme.bad);
    CHECK(style_at(b, 20U, 2U) == theme.bad);
    CHECK(style_at(b, 0U, 3U) == theme.warn);
    CHECK(style_at(b, 0U, 4U) == theme.text);
    CHECK(style_at(b, 0U, 5U) == theme.text);
    CHECK(style_at(b, 0U, 6U) == theme.text);
    CHECK(style_at(b, 0U, 7U) == theme.text);
}

TEST_CASE(log_draw_cuts_long_lines_and_handles_empty) {
    const bord::ui::Theme& theme{bord::ui::default_theme()};
    CellBuffer b{make(6U, 2U)};
    Canvas canvas{b};
    const std::vector<std::string> lines{"abcdefghijkl"};
    LogState s{};
    bord::ui::draw_log(canvas, s, takt::Span<const std::string>{lines.data(), lines.size()}, theme);
    CHECK(row_text(b, 0U) == "abcde\xE2\x80\xA6");
    CellBuffer b2{make(6U, 2U)};
    Canvas canvas2{b2};
    bord::ui::draw_log(canvas2, s, takt::Span<const std::string>{}, theme);
    CHECK(row_text(b2, 0U) == "      ");
}

TEST_CASE(log_navigate_moves_along_long_lines) {
    const bord::ui::Theme& theme{bord::ui::default_theme()};
    std::string digits{};
    for (std::size_t i{0U}; i < 50U; ++i) {
        digits.push_back(static_cast<char>('0' + (i % 10U)));
    }
    const std::vector<std::string> lines{"short", digits};
    const takt::Span<const std::string> span{lines.data(), lines.size()};
    LogState s{};
    const auto rows{[&s, &span, &theme]() {
        CellBuffer b{make(20U, 2U)};
        Canvas canvas{b};
        bord::ui::draw_log(canvas, s, span, theme);
        return std::vector<std::string>{row_text(b, 0U), row_text(b, 1U)};
    }};
    CHECK(rows()[1] == "0123456789012345678\xE2\x80\xA6");
    CHECK(s.cuts_lines());
    CHECK(s.beyond == 30U);
    CHECK(bord::ui::log_navigate(s, Event::key_event(Key::kRight), 2U, 2U));
    CHECK(s.column == 16U);
    CHECK(rows()[1] == "\xE2\x80\xA6" "789012345678901234\xE2\x80\xA6");
    CHECK(rows()[0] == "\xE2\x80\xA6                   ");  // the short line is left of the view
    CHECK(bord::ui::log_navigate(s, Event::key_event(Key::kRight), 2U, 2U));
    CHECK(s.column == 30U);                                     // as far as the end of the longest line
    CHECK(rows()[1] == "\xE2\x80\xA6" "1234567890123456789");
    CHECK(s.beyond == 0U);
    CHECK(bord::ui::log_navigate(s, Event::key_event(Key::kRight), 2U, 2U));  // used, but there is no more
    CHECK(s.column == 30U);
    CHECK(s.cuts_lines());
    CHECK(s.follow);  // moving along the lines is not scrolling
    CHECK(bord::ui::log_navigate(s, Event::key_event(Key::kLeft), 2U, 2U));
    CHECK(s.column == 14U);
    CHECK(bord::ui::log_navigate(s, Event::key_event(Key::kLeft), 2U, 2U));
    CHECK(s.column == 0U);
    CHECK(s.beyond == 30U);
    CHECK(bord::ui::log_navigate(s, Event::key_event(Key::kLeft), 2U, 2U));
    CHECK(s.column == 0U);
    CHECK(rows()[0] == "short               ");
    // Home is the start of the lines as well.
    CHECK(bord::ui::log_navigate(s, Event::key_event(Key::kRight), 2U, 2U));
    CHECK(bord::ui::log_navigate(s, Event::key_event(Key::kHome), 2U, 2U));
    CHECK(s.column == 0U);
}

TEST_CASE(log_navigate_keys_and_follow) {
    LogState s{};  // following, 20 lines, page 5: last first line is 15
    CHECK(bord::ui::log_navigate(s, Event::key_event(Key::kUp), 20U, 5U));
    CHECK(!s.follow);
    CHECK(s.offset == 14U);
    CHECK(bord::ui::log_navigate(s, Event::key_event(Key::kPageUp), 20U, 5U));
    CHECK(s.offset == 9U);
    CHECK(bord::ui::log_navigate(s, Event::key_event(Key::kHome), 20U, 5U));
    CHECK(s.offset == 0U);
    CHECK(!s.follow);
    CHECK(bord::ui::log_navigate(s, Event::key_event(Key::kUp), 20U, 5U));
    CHECK(s.offset == 0U);
    CHECK(bord::ui::log_navigate(s, Event::key_event(Key::kDown), 20U, 5U));
    CHECK(s.offset == 1U);
    CHECK(bord::ui::log_navigate(s, Event::key_event(Key::kPageDown), 20U, 5U));
    CHECK(s.offset == 6U);
    CHECK(!s.follow);
    CHECK(bord::ui::log_navigate(s, Event::key_event(Key::kEnd), 20U, 5U));
    CHECK(s.follow);
    CHECK(s.offset == 15U);
    CHECK(bord::ui::log_navigate(s, Event::key_event(Key::kUp), 20U, 5U));
    CHECK(bord::ui::log_navigate(s, Event::key_event(Key::kDown), 20U, 5U));
    CHECK(s.follow);  // scrolling down to the end follows again
    CHECK(!bord::ui::log_navigate(s, Event::key_event(Key::kEnter), 20U, 5U));
    CHECK(!bord::ui::log_navigate(s, Event::char_event(U'k'), 20U, 5U));
    CHECK(!bord::ui::log_navigate(s, Event::resize_event(5U, 5U), 20U, 5U));
}

TEST_CASE(log_navigate_wheel) {
    LogState s{};
    CHECK(bord::ui::log_navigate(s, wheel(MouseAction::kWheelUp), 20U, 5U));
    CHECK(!s.follow);
    CHECK(s.offset == 12U);
    CHECK(bord::ui::log_navigate(s, wheel(MouseAction::kWheelDown), 20U, 5U));
    CHECK(s.offset == 15U);
    CHECK(s.follow);
    Event press{};
    press.type = bord::term::EventType::kMouse;
    CHECK(!bord::ui::log_navigate(s, press, 20U, 5U));
}

TEST_CASE(log_navigate_short_logs_keep_following) {
    LogState s{};
    CHECK(bord::ui::log_navigate(s, Event::key_event(Key::kUp), 3U, 5U));
    CHECK(s.follow);
    CHECK(s.offset == 0U);
    CHECK(bord::ui::log_navigate(s, Event::key_event(Key::kHome), 0U, 5U));
    CHECK(s.follow);
    CHECK(bord::ui::log_navigate(s, Event::key_event(Key::kPageDown), 0U, 0U));
    CHECK(s.follow);
}
