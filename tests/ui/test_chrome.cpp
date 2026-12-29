#include <array>
#include <string>

#include "bord/term/utf8.hpp"
#include "bord/ui/chrome.hpp"
#include "bord/ui/theme.hpp"
#include "test_framework.hpp"

// Tests of bord/ui/chrome.hpp.

namespace {

using bord::term::Cell;
using bord::term::CellBuffer;
using bord::term::Event;
using bord::term::Key;
using bord::ui::BoxStyle;
using bord::ui::Canvas;
using bord::ui::DialogState;
using bord::ui::Rect;
using bord::ui::Theme;

CellBuffer make(const std::uint16_t w, const std::uint16_t h) {
    CellBuffer b;
    CHECK(b.resize(w, h) == takt::Status::kOk);
    return b;
}

char32_t at(const CellBuffer& b, const std::uint16_t x, const std::uint16_t y) noexcept {
    const Cell* c{b.cell(x, y)};
    return (c != nullptr) ? c->ch : U'?';
}

bord::term::Style style_at(const CellBuffer& b, const std::uint16_t x, const std::uint16_t y) noexcept {
    const Cell* c{b.cell(x, y)};
    return (c != nullptr) ? c->style : bord::term::Style{};
}

std::string row(const CellBuffer& b, const std::uint16_t y) {
    std::string s;
    for (std::uint16_t x{0U}; x < b.columns(); ++x) {
        const char32_t ch{at(b, x, y)};
        bord::term::append_utf8(ch, s);
    }
    return s;
}

/// A theme whose styles are all distinguishable.
Theme test_theme() noexcept {
    Theme t{bord::ui::default_theme()};
    t.panel.fg = bord::term::Color::indexed(1U);
    t.border.fg = bord::term::Color::indexed(2U);
    t.border_focus.fg = bord::term::Color::indexed(3U);
    t.text.fg = bord::term::Color::indexed(4U);
    t.muted.fg = bord::term::Color::indexed(5U);
    t.accent.fg = bord::term::Color::indexed(6U);
    t.selection.fg = bord::term::Color::indexed(7U);
    t.hud.fg = bord::term::Color::indexed(9U);
    t.box = BoxStyle::kSingle;
    return t;
}

}  // namespace

TEST_CASE(panel_returns_the_inner_canvas_and_marks_focus) {
    const Theme t{test_theme()};
    CellBuffer b{make(20U, 8U)};
    Canvas c{b};
    const Canvas inner{bord::ui::draw_panel(c, Rect{2U, 1U, 10U, 5U}, "Hi", t, false)};
    CHECK(inner.width() == 8U);
    CHECK(inner.height() == 3U);
    CHECK(inner.area() == (Rect{3U, 2U, 8U, 3U}));
    CHECK(at(b, 2U, 1U) == U'┌');
    CHECK(style_at(b, 2U, 1U) == t.border);
    CHECK(row(b, 1U).find("Hi") != std::string::npos);
    static_cast<void>(bord::ui::draw_panel(c, Rect{2U, 1U, 10U, 5U}, "Hi", t, true));
    CHECK(style_at(b, 2U, 1U) == t.border_focus);
    CHECK(style_at(b, 5U, 3U) == t.panel);
}

TEST_CASE(tabs_mark_the_active_one_and_report_starts) {
    const Theme t{test_theme()};
    CellBuffer b{make(20U, 1U)};
    Canvas c{b};
    const std::array<std::string_view, 3U> titles{"One", "Two", "Six"};
    std::array<std::uint16_t, 3U> starts{};
    bord::ui::draw_tabs(c, takt::Span<const std::string_view>{titles.data(), titles.size()}, 1U, t,
                        takt::Span<std::uint16_t>{starts.data(), starts.size()});
    CHECK(row(b, 0U).substr(0U, 5U) == " One ");
    CHECK(starts[0] == 0U);
    CHECK(starts[1] == 6U);
    CHECK(starts[2] == 12U);
    CHECK(at(b, 5U, 0U) == U'│');
    CHECK(style_at(b, 6U, 0U) == t.selection);
    CHECK(style_at(b, 7U, 0U) == t.selection);
    CHECK(style_at(b, 0U, 0U) != t.selection);
    CHECK(at(b, 7U, 0U) == U'T');
}

TEST_CASE(tabs_that_do_not_fit_are_not_written) {
    const Theme t{test_theme()};
    CellBuffer b{make(8U, 1U)};
    Canvas c{b};
    const std::array<std::string_view, 3U> titles{"One", "Two", "Six"};
    std::array<std::uint16_t, 3U> starts{99U, 99U, 99U};
    bord::ui::draw_tabs(c, takt::Span<const std::string_view>{titles.data(), titles.size()}, 0U, t,
                        takt::Span<std::uint16_t>{starts.data(), starts.size()});
    CHECK(starts[0] == 0U);
    CHECK(starts[1] == 6U);
    CHECK(starts[2] == 99U);
}

TEST_CASE(dialog_navigate_moves_chooses_and_cancels) {
    DialogState s{};
    CHECK(bord::ui::dialog_navigate(s, Event::key_event(Key::kRight), 3U) == -1);
    CHECK(s.selected == 1U);
    CHECK(bord::ui::dialog_navigate(s, Event::key_event(Key::kRight), 3U) == -1);
    CHECK(bord::ui::dialog_navigate(s, Event::key_event(Key::kRight), 3U) == -1);
    CHECK(s.selected == 2U);
    CHECK(bord::ui::dialog_navigate(s, Event::key_event(Key::kTab), 3U) == -1);
    CHECK(s.selected == 0U);
    CHECK(bord::ui::dialog_navigate(s, Event::key_event(Key::kTab, bord::term::mod::kShift), 3U) == -1);
    CHECK(s.selected == 2U);
    CHECK(bord::ui::dialog_navigate(s, Event::key_event(Key::kLeft), 3U) == -1);
    CHECK(s.selected == 1U);
    CHECK(bord::ui::dialog_navigate(s, Event::key_event(Key::kEnter), 3U) == 1);
    CHECK(bord::ui::dialog_navigate(s, Event::key_event(Key::kEscape), 3U) == 3);
    CHECK(bord::ui::dialog_navigate(s, Event::char_event(U'x'), 3U) == -1);
    CHECK(bord::ui::dialog_navigate(s, Event::key_event(Key::kEnter), 0U) == -1);
}

TEST_CASE(dialog_is_centred_and_dims_the_rest) {
    const Theme t{test_theme()};
    CellBuffer b{make(40U, 12U)};
    Canvas c{b};
    c.text(0U, 0U, "background", t.text);
    const std::array<std::string_view, 2U> buttons{"OK", "Cancel"};
    DialogState state{};
    state.selected = 1U;
    const Rect box{bord::ui::draw_dialog(c, "Title", "Hello world", takt::Span<const std::string_view>{
                                                                         buttons.data(), buttons.size()},
                                         state, t)};
    CHECK(box.width > 0U);
    CHECK(box.height == 5U);
    CHECK(box.x == ((40U - box.width) / 2U));
    CHECK(box.y == ((12U - box.height) / 2U));
    CHECK(at(b, 0U, 0U) == U'b');
    CHECK((style_at(b, 0U, 0U).attrs & bord::term::attr::kDim) != 0U);
    CHECK((style_at(b, 39U, 11U).attrs & bord::term::attr::kDim) != 0U);
    CHECK(at(b, box.x, box.y) == U'┌');
    CHECK((style_at(b, box.x + 1U, box.y + 2U).attrs & bord::term::attr::kDim) == 0U);
    // Message on the first inner row; buttons on the last inner row, the selected one highlighted.
    CHECK(row(b, static_cast<std::uint16_t>(box.y + 1U)).find("Hello world") != std::string::npos);
    const std::string last{row(b, static_cast<std::uint16_t>(box.y + box.height - 2U))};
    CHECK(last.find("[ OK ]") != std::string::npos);
    CHECK(last.find("[ Cancel ]") != std::string::npos);
    const std::size_t cancel_col{last.find("[ Cancel ]")};
    CHECK(style_at(b, static_cast<std::uint16_t>(cancel_col), static_cast<std::uint16_t>(box.y + box.height - 2U)) ==
          t.selection);
}

TEST_CASE(dialog_wraps_long_messages_at_sixty_columns) {
    const Theme t{test_theme()};
    CellBuffer b{make(100U, 20U)};
    Canvas c{b};
    const std::string message(200U, 'a');
    const std::array<std::string_view, 1U> buttons{"OK"};
    DialogState state{};
    const Rect box{bord::ui::draw_dialog(c, "T", message, takt::Span<const std::string_view>{
                                                                   buttons.data(), buttons.size()},
                                         state, t)};
    CHECK(box.width <= 64U);
    CHECK(box.height > 5U);
}

// A text that is higher than the window scrolls, and says so; the buttons are always there.
// Enter must not choose what nobody can see.
TEST_CASE(dialog_takes_no_answer_in_a_window_too_small_for_the_question) {
    const Theme t{test_theme()};
    const std::array<std::string_view, 2U> buttons{"Delete permanently", "Skip"};
    const takt::Span<const std::string_view> labels{buttons.data(), buttons.size()};
    DialogState state{1U};
    CellBuffer b{};
    const auto draw = [&](const std::uint16_t width, const std::uint16_t height) {
        b = make(width, height);
        Canvas c{b};
        static_cast<void>(bord::ui::draw_dialog(c, "Ask", "Delete it?", labels, state, t));
        std::string text{};
        for (std::uint16_t y{0U}; y < height; ++y) {
            text += row(b, y);
        }
        return text;
    };
    const auto enter = [&state]() {
        return bord::ui::dialog_navigate(state, Event::key_event(Key::kEnter), 2U);
    };
    CHECK(draw(60U, 4U).find("Delete it?") != std::string::npos);  // the lowest with a line of the text
    CHECK(enter() == 1);
    CHECK(draw(60U, 3U).find("too small") != std::string::npos);
    CHECK(enter() == -1);
    CHECK(bord::ui::dialog_navigate(state, Event::key_event(Key::kEscape), 2U) == 2);  // that is always possible
    // Too narrow for both buttons: the selected one is shown, and the arrows tell that there is another.
    const std::string narrow{draw(28U, 10U)};
    CHECK(narrow.find("‹ [ Skip ] ›") != std::string::npos);
    CHECK(narrow.find("permanently ]") == std::string::npos);
    CHECK(enter() == 1);
    CHECK(bord::ui::dialog_navigate(state, Event::key_event(Key::kLeft), 2U) == -1);
    CHECK(draw(30U, 10U).find("‹ [ Delete permanently ] ›") != std::string::npos);
    CHECK(enter() == 0);
    // Too narrow for that one: no answer until the window is larger.
    CHECK(draw(20U, 10U).find("Window too") != std::string::npos);
    CHECK(enter() == -1);
    static_cast<void>(draw(60U, 10U));
    CHECK(enter() == 0);
}

TEST_CASE(dialog_scrolls_a_text_that_does_not_fit) {
    const Theme t{test_theme()};
    std::string message{};
    for (int i{1}; i <= 30; ++i) {
        message += "line " + std::to_string(i) + ((i < 30) ? "\n" : "");
    }
    const std::array<std::string_view, 2U> buttons{"OK", "Cancel"};
    DialogState state{};
    CellBuffer b{make(40U, 10U)};
    const auto draw = [&]() {
        b = make(40U, 10U);
        Canvas c{b};
        const takt::Span<const std::string_view> labels{buttons.data(), buttons.size()};
        return bord::ui::draw_dialog(c, "T", message, labels, state, t);
    };
    const auto shows = [&b](const std::string& text) {
        for (std::uint16_t y{0U}; y < b.rows(); ++y) {
            if (row(b, y).find(text) != std::string::npos) {
                return true;
            }
        }
        return false;
    };
    const Rect box{draw()};
    CHECK(box.height == 10U);
    CHECK(shows("line 1 "));
    CHECK(shows("line 7 "));
    CHECK(!shows("line 8 "));
    CHECK(shows("[ OK ]"));
    const auto edge{static_cast<std::uint16_t>(box.x + box.width - 2U)};
    CHECK(at(b, edge, 1U) != U'▲');
    CHECK(at(b, edge, 7U) == U'▼');
    CHECK(bord::ui::dialog_navigate(state, Event::key_event(Key::kDown), 2U) == -1);
    static_cast<void>(draw());
    CHECK(!shows("line 1 "));
    CHECK(shows("line 8 "));
    CHECK(at(b, edge, 1U) == U'▲');
    CHECK(bord::ui::dialog_navigate(state, Event::key_event(Key::kPageDown), 2U) == -1);
    static_cast<void>(draw());
    CHECK(shows("line 9 "));
    CHECK(shows("line 15 "));
    for (int i{0}; i < 100; ++i) {
        CHECK(bord::ui::dialog_navigate(state, Event::key_event(Key::kDown), 2U) == -1);
    }
    static_cast<void>(draw());
    CHECK(shows("line 24 "));
    CHECK(shows("line 30"));
    CHECK(shows("[ OK ]"));
    CHECK(at(b, edge, 7U) != U'▼');
    CHECK(bord::ui::dialog_navigate(state, Event::key_event(Key::kUp), 2U) == -1);
    static_cast<void>(draw());
    CHECK(shows("line 23 "));  // one key back, however often Down was pressed at the end
    CHECK(bord::ui::dialog_navigate(state, Event::key_event(Key::kHome), 2U) == -1);
    static_cast<void>(draw());
    CHECK(shows("line 1 "));
    CHECK(bord::ui::dialog_navigate(state, Event::key_event(Key::kEnter), 2U) == 0);  // and the buttons still work
    CHECK(state.selected == 0U);
}

TEST_CASE(scroll_state_keeps_within_the_text) {
    bord::ui::ScrollState s{};
    s.fit(5U, 10U);
    CHECK(s.end == 0U);
    CHECK(!bord::ui::scroll_navigate(s, Event::key_event(Key::kDown)));  // it fits: the key is not used
    s.fit(20U, 10U);
    CHECK(bord::ui::scroll_navigate(s, Event::key_event(Key::kEnd)));
    CHECK(s.first == 10U);
    s.fit(20U, 15U);  // the window got higher
    CHECK(s.first == 5U);
    Event wheel{};
    wheel.type = bord::term::EventType::kMouse;
    wheel.mouse_action = bord::term::MouseAction::kWheelUp;
    CHECK(bord::ui::scroll_navigate(s, wheel));
    CHECK(s.first == 2U);
    CHECK(!bord::ui::scroll_navigate(s, Event::char_event(U'x')));
    s.fit(0U, 0U);
    CHECK(s.first == 0U);
    CHECK(s.page == 1U);
}

TEST_CASE(card_border_follows_the_highlight) {
    const Theme t{test_theme()};
    CellBuffer b{make(16U, 7U)};
    Canvas c{b};
    const Rect r{1U, 0U, 12U, 6U};
    const bord::ui::CardInfo card{"Files", "Browse", U'#', U'!'};
    bord::ui::draw_card(c, r, card, 0.2F, t);
    CHECK(at(b, 1U, 0U) == U'┌');
    CHECK(style_at(b, 1U, 0U) == t.border);
    bord::ui::draw_card(c, r, card, 0.6F, t);
    CHECK(style_at(b, 1U, 0U) == t.accent);
    CHECK(at(b, 1U, 0U) == U'┌');
    bord::ui::draw_card(c, r, card, 1.0F, t);
    CHECK(at(b, 1U, 0U) == U'┏');
}

TEST_CASE(card_content_icon_title_subtitle_badge) {
    const Theme t{test_theme()};
    CellBuffer b{make(16U, 7U)};
    Canvas c{b};
    const bord::ui::CardInfo card{"Files", "Browse", U'#', U'!'};
    bord::ui::draw_card(c, Rect{0U, 0U, 12U, 6U}, card, 0.0F, t);
    CHECK(at(b, 5U, 1U) == U'#');  // inner width 10: (10 - 1) / 2 = 4, plus the border
    CHECK(row(b, 2U).find("Files") != std::string::npos);
    CHECK((style_at(b, 4U, 2U).attrs & bord::term::attr::kBold) != 0U);
    CHECK(row(b, 3U).find("Browse") != std::string::npos);
    CHECK(style_at(b, 4U, 3U) == t.muted);
    CHECK(at(b, 10U, 0U) == U'!');
}

TEST_CASE(bar_aligns_left_center_right) {
    const Theme t{test_theme()};
    CellBuffer b{make(20U, 1U)};
    Canvas c{b};
    bord::ui::draw_bar(c, 0U, "left", "mid", "right", t);
    CHECK(row(b, 0U).substr(0U, 4U) == "left");
    CHECK(row(b, 0U).substr(8U, 3U) == "mid");
    CHECK(row(b, 0U).substr(15U, 5U) == "right");
    CHECK(style_at(b, 12U, 0U) == t.hud);
}

TEST_CASE(bar_drops_center_first_then_right) {
    const Theme t{test_theme()};
    CellBuffer b{make(12U, 1U)};
    Canvas c{b};
    bord::ui::draw_bar(c, 0U, "left", "middle", "right", t);
    CHECK(row(b, 0U) == "left   right");
    bord::ui::draw_bar(c, 0U, "leftleft", "middle", "right", t);
    CHECK(row(b, 0U) == "leftleft    ");
    bord::ui::draw_bar(c, 0U, "a very long left text", "", "", t);
    CHECK(row(b, 0U) == "a very long…");
}
