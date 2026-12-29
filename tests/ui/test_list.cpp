#include <string>
#include <vector>

#include "bord/term/cell_buffer.hpp"
#include "bord/term/utf8.hpp"
#include "bord/ui/canvas.hpp"
#include "bord/ui/list.hpp"
#include "test_framework.hpp"

// Tests of bord/ui/list.hpp.

namespace {

using bord::term::CellBuffer;
using bord::term::Event;
using bord::term::Key;
using bord::term::MouseAction;
using bord::term::MouseButton;
using bord::term::Style;
using bord::ui::Canvas;
using bord::ui::ListItem;
using bord::ui::ListState;
using bord::ui::Rect;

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

std::string row(const CellBuffer& b, const std::uint16_t y) {
    std::string s{};
    for (std::uint16_t x{0U}; x < b.columns(); ++x) {
        const char32_t ch{at(b, x, y)};
        if (ch != 0U) {
            bord::term::append_utf8(ch, s);
        }
    }
    return s;
}

std::vector<ListItem> make_items(const std::size_t n) {
    std::vector<ListItem> items{};
    for (std::size_t i{0U}; i < n; ++i) {
        ListItem item{};
        item.text = "item" + std::to_string(i);
        items.push_back(item);
    }
    return items;
}

Event key(const Key k) {
    return Event::key_event(k);
}

Event wheel(const MouseAction a) {
    Event e{};
    e.type = bord::term::EventType::kMouse;
    e.mouse_action = a;
    return e;
}

Event click(const std::uint16_t x, const std::uint16_t y) {
    Event e{};
    e.type = bord::term::EventType::kMouse;
    e.mouse_action = MouseAction::kPress;
    e.mouse_button = MouseButton::kLeft;
    e.x = x;
    e.y = y;
    return e;
}

}  // namespace

TEST_CASE(list_state_clamp) {
    ListState s{};
    s.selected = 50U;
    s.clamp(10U, 4U);
    CHECK(s.selected == 9U);
    CHECK(s.offset == 6U);
    s.selected = 2U;
    s.clamp(10U, 4U);
    CHECK(s.offset == 2U);
    s.selected = 5U;
    s.clamp(10U, 4U);
    CHECK(s.offset == 2U);
    s.clamp(0U, 4U);
    CHECK(s.selected == 0U);
    CHECK(s.offset == 0U);
    s.selected = 3U;
    s.offset = 9U;
    s.clamp(5U, 0U);  // page 0 behaves as 1
    CHECK(s.offset == 3U);
}

TEST_CASE(list_navigate_keys) {
    const Rect view{0U, 0U, 10U, 4U};
    ListState s{};
    CHECK(bord::ui::list_navigate(s, key(Key::kDown), 10U, view));
    CHECK(s.selected == 1U);
    CHECK(bord::ui::list_navigate(s, Event::char_event(U'j'), 10U, view));
    CHECK(s.selected == 2U);
    CHECK(bord::ui::list_navigate(s, Event::char_event(U'k'), 10U, view));
    CHECK(s.selected == 1U);
    CHECK(bord::ui::list_navigate(s, key(Key::kUp), 10U, view));
    CHECK(bord::ui::list_navigate(s, key(Key::kUp), 10U, view));
    CHECK(s.selected == 0U);
    CHECK(bord::ui::list_navigate(s, key(Key::kPageDown), 10U, view));
    CHECK(s.selected == 4U);
    CHECK(s.offset == 1U);
    CHECK(bord::ui::list_navigate(s, key(Key::kPageUp), 10U, view));
    CHECK(s.selected == 0U);
    CHECK(s.offset == 0U);
    CHECK(bord::ui::list_navigate(s, key(Key::kEnd), 10U, view));
    CHECK(s.selected == 9U);
    CHECK(s.offset == 6U);
    CHECK(bord::ui::list_navigate(s, key(Key::kDown), 10U, view));
    CHECK(s.selected == 9U);
    CHECK(bord::ui::list_navigate(s, key(Key::kHome), 10U, view));
    CHECK(s.selected == 0U);
    CHECK(bord::ui::list_navigate(s, Event::char_event(U'G'), 10U, view));
    CHECK(s.selected == 9U);
    CHECK(bord::ui::list_navigate(s, Event::char_event(U'g'), 10U, view));
    CHECK(s.selected == 0U);
    CHECK(!bord::ui::list_navigate(s, key(Key::kEnter), 10U, view));
    CHECK(!bord::ui::list_navigate(s, Event::char_event(U'x'), 10U, view));
    CHECK(!bord::ui::list_navigate(s, Event::char_event(U'j', bord::term::mod::kCtrl), 10U, view));
    CHECK(!bord::ui::list_navigate(s, Event::resize_event(10U, 10U), 10U, view));
}

TEST_CASE(list_navigate_wheel_and_click) {
    const Rect view{2U, 3U, 10U, 4U};
    ListState s{};
    CHECK(bord::ui::list_navigate(s, wheel(MouseAction::kWheelDown), 10U, view));
    CHECK(s.selected == 3U);
    CHECK(bord::ui::list_navigate(s, wheel(MouseAction::kWheelDown), 10U, view));
    CHECK(s.selected == 6U);
    CHECK(bord::ui::list_navigate(s, wheel(MouseAction::kWheelUp), 10U, view));
    CHECK(s.selected == 3U);
    CHECK(bord::ui::list_navigate(s, wheel(MouseAction::kWheelUp), 10U, view));
    CHECK(bord::ui::list_navigate(s, wheel(MouseAction::kWheelUp), 10U, view));
    CHECK(s.selected == 0U);
    CHECK(bord::ui::list_navigate(s, key(Key::kEnd), 10U, view));
    CHECK(s.offset == 6U);
    CHECK(bord::ui::list_navigate(s, click(5U, 4U), 10U, view));  // second visible row
    CHECK(s.selected == 7U);
    // Outside the view: not used, state unchanged.
    CHECK(!bord::ui::list_navigate(s, click(5U, 2U), 10U, view));
    CHECK(!bord::ui::list_navigate(s, click(5U, 7U), 10U, view));
    CHECK(!bord::ui::list_navigate(s, click(1U, 4U), 10U, view));
    CHECK(!bord::ui::list_navigate(s, click(12U, 4U), 10U, view));
    CHECK(s.selected == 7U);
    Event right{click(5U, 4U)};
    right.mouse_button = MouseButton::kRight;
    CHECK(!bord::ui::list_navigate(s, right, 10U, view));
    Event release{click(5U, 4U)};
    release.mouse_action = MouseAction::kRelease;
    CHECK(!bord::ui::list_navigate(s, release, 10U, view));
    // A click on a blank row below the last item.
    ListState t{};
    CHECK(!bord::ui::list_navigate(t, click(3U, 6U), 2U, view));
    CHECK(t.selected == 0U);
}

TEST_CASE(list_navigate_empty) {
    const Rect view{0U, 0U, 10U, 4U};
    ListState s{};
    CHECK(bord::ui::list_navigate(s, key(Key::kDown), 0U, view));
    CHECK(s.selected == 0U);
    CHECK(bord::ui::list_navigate(s, key(Key::kEnd), 0U, view));
    CHECK(s.selected == 0U);
    CHECK(bord::ui::list_navigate(s, key(Key::kPageDown), 0U, view));
    CHECK(bord::ui::list_navigate(s, wheel(MouseAction::kWheelDown), 0U, view));
    CHECK(s.selected == 0U);
    CHECK(s.offset == 0U);
    CHECK(!bord::ui::list_navigate(s, click(1U, 1U), 0U, view));
    const Rect empty_view{};
    CHECK(bord::ui::list_navigate(s, key(Key::kDown), 3U, empty_view));
    CHECK(s.selected == 1U);
}

TEST_CASE(draw_list_selection_focused_and_not) {
    const bord::ui::Theme& theme{bord::ui::default_theme()};
    CellBuffer b{make(8U, 3U)};
    Canvas canvas{b};
    ListState s{};
    s.selected = 1U;
    const std::vector<ListItem> items{make_items(3U)};
    bord::ui::draw_list(canvas, s, takt::Span<const ListItem>{items.data(), items.size()}, theme, true);
    CHECK(row(b, 0U) == "item0   ");
    CHECK(row(b, 1U) == "item1   ");
    CHECK(style_at(b, 0U, 0U) == theme.text);
    CHECK(style_at(b, 0U, 1U) == theme.selection);
    CHECK(style_at(b, 7U, 1U) == theme.selection);  // filled across the full width
    CHECK(style_at(b, 0U, 2U) == theme.text);

    CellBuffer b2{make(8U, 3U)};
    Canvas canvas2{b2};
    bord::ui::draw_list(canvas2, s, takt::Span<const ListItem>{items.data(), items.size()}, theme, false);
    Style expected{theme.muted};
    expected.attrs = static_cast<std::uint8_t>(expected.attrs | bord::term::attr::kReverse);
    CHECK(style_at(b2, 0U, 1U) == expected);
    CHECK(style_at(b2, 7U, 1U) == expected);
    CHECK(at(b2, 0U, 1U) == U'i');
}

TEST_CASE(draw_list_icons_marks_styles_and_cut_text) {
    const bord::ui::Theme& theme{bord::ui::default_theme()};
    CellBuffer b{make(10U, 4U)};
    Canvas canvas{b};
    std::vector<ListItem> items{};
    ListItem a{};
    a.text = "alpha";
    a.icon = U'*';
    items.push_back(a);
    ListItem m{};
    m.text = "beta";
    m.marked = true;
    items.push_back(m);
    ListItem am{};
    am.text = "g";
    am.icon = U'#';
    am.marked = true;
    items.push_back(am);
    ListItem l{};
    l.text = "a very long text";
    l.has_style = true;
    l.style.fg = bord::term::Color::indexed(2U);
    items.push_back(l);
    ListState s{};
    s.selected = 99U;  // beyond the end: nothing highlighted
    bord::ui::draw_list(canvas, s, takt::Span<const ListItem>{items.data(), items.size()}, theme, true);
    CHECK(row(b, 0U) == "* alpha   ");
    CHECK(row(b, 1U) == "\xE2\x9C\x93 beta    ");
    CHECK(row(b, 2U) == "# \xE2\x9C\x93 g     ");
    CHECK(at(b, 9U, 3U) == U'…');
    CHECK(at(b, 0U, 3U) == U'a');
    CHECK(style_at(b, 0U, 3U) == l.style);
    CHECK(style_at(b, 0U, 0U) == theme.text);
}

TEST_CASE(draw_list_scrolls_with_offset) {
    const bord::ui::Theme& theme{bord::ui::default_theme()};
    CellBuffer b{make(8U, 3U)};
    Canvas canvas{b};
    const std::vector<ListItem> items{make_items(10U)};
    ListState s{};
    s.selected = 5U;
    s.offset = 4U;
    bord::ui::draw_list(canvas, s, takt::Span<const ListItem>{items.data(), items.size()}, theme, true);
    CHECK(at(b, 4U, 0U) == U'4');
    CHECK(at(b, 4U, 1U) == U'5');
    CHECK(at(b, 4U, 2U) == U'6');
    CHECK(style_at(b, 0U, 1U) == theme.selection);
    CHECK(style_at(b, 6U, 1U) == theme.selection);
    // The scroll bar column is not part of the highlight.
    CHECK(at(b, 7U, 0U) != U' ');
}

TEST_CASE(draw_list_scroll_bar_thumb_positions) {
    const bord::ui::Theme& theme{bord::ui::default_theme()};
    const std::vector<ListItem> items{make_items(12U)};
    const takt::Span<const ListItem> span{items.data(), items.size()};
    {
        CellBuffer b{make(8U, 4U)};
        Canvas canvas{b};
        const ListState s{};
        bord::ui::draw_list(canvas, s, span, theme, true);
        // thumb size 4*4/12 = 1, at the top
        CHECK(at(b, 7U, 0U) == U'█');
        CHECK(style_at(b, 7U, 0U) == theme.accent);
        CHECK(at(b, 7U, 1U) == U'│');
        CHECK(style_at(b, 7U, 1U) == theme.border);
        CHECK(at(b, 7U, 3U) == U'│');
    }
    {
        CellBuffer b{make(8U, 4U)};
        Canvas canvas{b};
        ListState s{};
        s.selected = 11U;
        s.clamp(12U, 4U);
        bord::ui::draw_list(canvas, s, span, theme, true);
        CHECK(at(b, 7U, 0U) == U'│');
        CHECK(at(b, 7U, 3U) == U'█');
        CHECK(at(b, 4U, 3U) == U'1');
    }
    {
        // Half the items fit: the thumb is half the track.
        CellBuffer b{make(8U, 4U)};
        Canvas canvas{b};
        const std::vector<ListItem> eight{make_items(8U)};
        const ListState s{};
        bord::ui::draw_list(canvas, s, takt::Span<const ListItem>{eight.data(), eight.size()}, theme, true);
        CHECK(at(b, 7U, 0U) == U'█');
        CHECK(at(b, 7U, 1U) == U'█');
        CHECK(at(b, 7U, 2U) == U'│');
    }
    {
        // No bar when everything fits.
        CellBuffer b{make(8U, 4U)};
        Canvas canvas{b};
        const std::vector<ListItem> four{make_items(4U)};
        const ListState s{};
        bord::ui::draw_list(canvas, s, takt::Span<const ListItem>{four.data(), four.size()}, theme, true);
        CHECK(at(b, 7U, 0U) == U' ');
    }
}

TEST_CASE(draw_list_text_stops_before_scroll_bar) {
    const bord::ui::Theme& theme{bord::ui::default_theme()};
    CellBuffer b{make(6U, 2U)};
    Canvas canvas{b};
    std::vector<ListItem> items{make_items(3U)};
    items[0].text = "abcdefghij";
    const ListState s{};
    bord::ui::draw_list(canvas, s, takt::Span<const ListItem>{items.data(), items.size()}, theme, true);
    CHECK(at(b, 4U, 0U) == U'…');
    CHECK(at(b, 5U, 0U) == U'█');
}

TEST_CASE(draw_list_empty_inputs_do_not_crash) {
    const bord::ui::Theme& theme{bord::ui::default_theme()};
    CellBuffer b{make(4U, 2U)};
    Canvas canvas{b};
    const ListState s{};
    bord::ui::draw_list(canvas, s, takt::Span<const ListItem>{}, theme, true);
    CHECK(at(b, 0U, 0U) == U' ');
    Canvas none{b, Rect{0U, 0U, 0U, 0U}};
    const std::vector<ListItem> items{make_items(2U)};
    bord::ui::draw_list(none, s, takt::Span<const ListItem>{items.data(), items.size()}, theme, true);
    CHECK(at(b, 0U, 0U) == U' ');
}
