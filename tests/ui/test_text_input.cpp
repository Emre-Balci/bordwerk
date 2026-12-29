#include <string>

#include "bord/term/cell_buffer.hpp"
#include "bord/term/utf8.hpp"
#include "bord/ui/canvas.hpp"
#include "bord/ui/text_input.hpp"
#include "test_framework.hpp"

// Tests of bord/ui/text_input.hpp.

namespace {

using bord::term::CellBuffer;
using bord::term::Event;
using bord::term::Key;
using bord::term::Style;
using bord::ui::Canvas;
using bord::ui::InputResult;
using bord::ui::TextInput;

char32_t at(const CellBuffer& b, const std::uint16_t x, const std::uint16_t y) noexcept {
    const bord::term::Cell* c{b.cell(x, y)};
    return (c != nullptr) ? c->ch : U'?';
}

Style style_at(const CellBuffer& b, const std::uint16_t x, const std::uint16_t y) noexcept {
    const bord::term::Cell* c{b.cell(x, y)};
    return (c != nullptr) ? c->style : Style{};
}

std::string row_text(const CellBuffer& b) {
    std::string s{};
    for (std::uint16_t x{0U}; x < b.columns(); ++x) {
        const char32_t ch{at(b, x, 0U)};
        if (ch != 0U) {
            bord::term::append_utf8(ch, s);
        }
    }
    return s;
}

InputResult key(TextInput& in, const Key k, const std::uint8_t mods = bord::term::mod::kNone) {
    return in.handle(Event::key_event(k, mods));
}

InputResult ch(TextInput& in, const char32_t c) {
    return in.handle(Event::char_event(c));
}

InputResult ctrl(TextInput& in, const char32_t c) {
    return in.handle(Event::char_event(c, bord::term::mod::kCtrl));
}

void type(TextInput& in, const std::string_view utf8) {
    std::size_t pos{0U};
    while (pos < utf8.size()) {
        const bord::term::Utf8Step step{bord::term::decode_utf8(utf8.substr(pos))};
        CHECK(ch(in, step.ch) == InputResult::kChanged);
        pos += step.length;
    }
}

Event paste(const std::string& text) {
    Event e{};
    e.type = bord::term::EventType::kPaste;
    e.text = text;
    return e;
}

CellBuffer make(const std::uint16_t w) {
    CellBuffer b;
    CHECK(b.resize(w, 1U) == takt::Status::kOk);
    return b;
}

}  // namespace

TEST_CASE(text_input_typing_and_cursor_ascii) {
    TextInput in{};
    type(in, "abc");
    CHECK(in.text() == "abc");
    CHECK(in.cursor() == 3U);
    CHECK(key(in, Key::kLeft) == InputResult::kHandled);
    CHECK(in.cursor() == 2U);
    CHECK(ch(in, U'X') == InputResult::kChanged);
    CHECK(in.text() == "abXc");
    CHECK(in.cursor() == 3U);
    CHECK(key(in, Key::kHome) == InputResult::kHandled);
    CHECK(in.cursor() == 0U);
    CHECK(key(in, Key::kLeft) == InputResult::kHandled);
    CHECK(in.cursor() == 0U);
    CHECK(key(in, Key::kEnd) == InputResult::kHandled);
    CHECK(in.cursor() == 4U);
    CHECK(key(in, Key::kRight) == InputResult::kHandled);
    CHECK(in.cursor() == 4U);
    CHECK(ctrl(in, U'a') == InputResult::kHandled);
    CHECK(in.cursor() == 0U);
    CHECK(ctrl(in, U'e') == InputResult::kHandled);
    CHECK(in.cursor() == 4U);
}

TEST_CASE(text_input_backspace_and_delete) {
    TextInput in{};
    in.set_text("abcd");
    CHECK(in.cursor() == 4U);
    CHECK(key(in, Key::kBackspace) == InputResult::kChanged);
    CHECK(in.text() == "abc");
    CHECK(key(in, Key::kDelete) == InputResult::kHandled);  // at the end: nothing
    key(in, Key::kHome);
    CHECK(key(in, Key::kBackspace) == InputResult::kHandled);
    CHECK(in.text() == "abc");
    CHECK(key(in, Key::kDelete) == InputResult::kChanged);
    CHECK(in.text() == "bc");
    CHECK(in.cursor() == 0U);
}

TEST_CASE(text_input_multibyte_cursor_and_deletion) {
    TextInput in{};
    type(in, "a\xC3\xA9中b");  // a é 中 b: 1 + 2 + 3 + 1 bytes
    CHECK(in.text().size() == 7U);
    CHECK(in.cursor() == 7U);
    key(in, Key::kLeft);
    CHECK(in.cursor() == 6U);
    key(in, Key::kLeft);
    CHECK(in.cursor() == 3U);
    key(in, Key::kLeft);
    CHECK(in.cursor() == 1U);
    key(in, Key::kRight);
    CHECK(in.cursor() == 3U);
    CHECK(key(in, Key::kBackspace) == InputResult::kChanged);
    CHECK(in.text() == "a中b");
    CHECK(in.cursor() == 1U);
    CHECK(key(in, Key::kDelete) == InputResult::kChanged);
    CHECK(in.text() == "ab");
    CHECK(ch(in, U'中') == InputResult::kChanged);
    CHECK(in.text() == "a中b");
    CHECK(in.cursor() == 4U);
    CHECK(ch(in, U'é') == InputResult::kChanged);
    CHECK(in.text() == "a中\xC3\xA9" "b");
    CHECK(in.cursor() == 6U);
}

TEST_CASE(text_input_line_and_word_deletion) {
    TextInput in{};
    in.set_text("one two  three");
    CHECK(ctrl(in, U'w') == InputResult::kChanged);
    CHECK(in.text() == "one two  ");
    CHECK(ctrl(in, U'w') == InputResult::kChanged);  // spaces before the word go too
    CHECK(in.text() == "one ");
    CHECK(ctrl(in, U'w') == InputResult::kChanged);
    CHECK(in.text().empty());
    CHECK(ctrl(in, U'w') == InputResult::kHandled);
    in.set_text("abc def");
    key(in, Key::kLeft);
    key(in, Key::kLeft);  // between "d" and "ef"
    CHECK(ctrl(in, U'k') == InputResult::kChanged);
    CHECK(in.text() == "abc d");
    CHECK(ctrl(in, U'k') == InputResult::kHandled);
    CHECK(ctrl(in, U'u') == InputResult::kChanged);
    CHECK(in.text().empty());
    CHECK(in.cursor() == 0U);
    CHECK(ctrl(in, U'u') == InputResult::kHandled);
    // Word deletion on multi-byte text.
    in.set_text("caf\xC3\xA9 \xE4\xB8\xAD\xE6\x96\x87");
    CHECK(ctrl(in, U'w') == InputResult::kChanged);
    CHECK(in.text() == "caf\xC3\xA9 ");
    CHECK(ctrl(in, U'w') == InputResult::kChanged);
    CHECK(in.text().empty());
    // Kill to start/end keep multi-byte text valid.
    in.set_text("\xC3\xA9\xC3\xA9\xC3\xA9");
    key(in, Key::kLeft);
    CHECK(ctrl(in, U'u') == InputResult::kChanged);
    CHECK(in.text() == "\xC3\xA9");
}

TEST_CASE(text_input_max_bytes) {
    TextInput in{};
    in.set_max_bytes(4U);
    CHECK(in.max_bytes() == 4U);
    type(in, "abc");
    CHECK(ch(in, U'中') == InputResult::kHandled);  // 3 bytes do not fit in 1
    CHECK(in.text() == "abc");
    CHECK(ch(in, U'd') == InputResult::kChanged);
    CHECK(ch(in, U'e') == InputResult::kHandled);
    CHECK(in.text() == "abcd");
    in.set_text("a\xE4\xB8\xAD\xE6\x96\x87");  // a + 2 CJK = 7 bytes; cut to 4 on a boundary: "a中"
    CHECK(in.text() == "a\xE4\xB8\xAD");
    CHECK(in.cursor() == 4U);
    in.set_max_bytes(3U);
    in.set_text("\xC3\xA9\xC3\xA9");
    CHECK(in.text() == "\xC3\xA9");
    in.set_max_bytes(5U);
    in.set_text("");
    CHECK(in.handle(paste("abcdefgh")) == InputResult::kChanged);
    CHECK(in.text() == "abcde");
    CHECK(in.handle(paste("x")) == InputResult::kHandled);
}

TEST_CASE(text_input_paste) {
    TextInput in{};
    in.set_text("ad");
    key(in, Key::kLeft);
    CHECK(in.handle(paste("b\r\nc\n")) == InputResult::kChanged);
    CHECK(in.text() == "abcd");
    CHECK(in.cursor() == 3U);
    CHECK(in.handle(paste("\r\n")) == InputResult::kHandled);
    CHECK(in.handle(paste("\xC3\xA9")) == InputResult::kChanged);
    CHECK(in.text() == "abc\xC3\xA9" "d");
}

TEST_CASE(text_input_enter_escape_and_ignored_events) {
    TextInput in{};
    in.set_text("x");
    CHECK(key(in, Key::kEnter) == InputResult::kSubmitted);
    CHECK(key(in, Key::kEscape) == InputResult::kCancelled);
    CHECK(in.text() == "x");
    CHECK(key(in, Key::kTab) == InputResult::kIgnored);
    CHECK(key(in, Key::kUp) == InputResult::kIgnored);
    CHECK(key(in, Key::kF5) == InputResult::kIgnored);
    CHECK(ctrl(in, U'z') == InputResult::kIgnored);
    CHECK(in.handle(Event::char_event(U'q', bord::term::mod::kAlt)) == InputResult::kIgnored);
    CHECK(ch(in, U'\x07') == InputResult::kIgnored);
    CHECK(ch(in, U'\x7F') == InputResult::kIgnored);
    CHECK(in.handle(Event::resize_event(3U, 3U)) == InputResult::kIgnored);
    CHECK(in.text() == "x");
}

TEST_CASE(text_input_draw_text_placeholder_and_cursor) {
    const bord::ui::Theme& theme{bord::ui::default_theme()};
    CellBuffer b{make(10U)};
    Canvas canvas{b};
    TextInput in{};
    CHECK(in.draw(canvas, theme, "type here") == 0U);
    CHECK(row_text(b) == "type here ");
    CHECK(style_at(b, 0U, 0U) == theme.muted);
    in.set_text("hello");
    CellBuffer b2{make(10U)};
    Canvas canvas2{b2};
    CHECK(in.draw(canvas2, theme, "type here") == 5U);
    CHECK(row_text(b2) == "hello     ");
    CHECK(style_at(b2, 0U, 0U) == theme.text);
    key(in, Key::kHome);
    CellBuffer b3{make(10U)};
    Canvas canvas3{b3};
    CHECK(in.draw(canvas3, theme) == 0U);
}

TEST_CASE(text_input_draw_scrolls_to_keep_cursor_visible) {
    const bord::ui::Theme& theme{bord::ui::default_theme()};
    TextInput in{};
    in.set_text("abcdefghij");  // 10 cells in a 5-wide canvas
    {
        CellBuffer b{make(5U)};
        Canvas canvas{b};
        CHECK(in.draw(canvas, theme) == 4U);
        CHECK(row_text(b) == "ghij ");  // cursor at the end: the last 4 cells and the cursor cell
    }
    {
        // Cursor moves left inside the view: no scrolling.
        key(in, Key::kLeft);
        CellBuffer b{make(5U)};
        Canvas canvas{b};
        CHECK(in.draw(canvas, theme) == 3U);
        CHECK(row_text(b) == "ghij ");
    }
    {
        // Past the left edge: the view follows the cursor.
        key(in, Key::kHome);
        CellBuffer b{make(5U)};
        Canvas canvas{b};
        CHECK(in.draw(canvas, theme) == 0U);
        CHECK(row_text(b) == "abcde");
    }
    {
        // Moving right to the edge scrolls just enough.
        for (int i{0}; i < 5; ++i) {
            key(in, Key::kRight);
        }
        CellBuffer b{make(5U)};
        Canvas canvas{b};
        CHECK(in.draw(canvas, theme) == 4U);
        CHECK(row_text(b) == "bcdef");
    }
    {
        // A text that fits again is shown from its start.
        in.set_text("abc");
        CellBuffer b{make(5U)};
        Canvas canvas{b};
        CHECK(in.draw(canvas, theme) == 3U);
        CHECK(row_text(b) == "abc  ");
    }
}

TEST_CASE(text_input_draw_with_wide_and_narrow_canvases) {
    const bord::ui::Theme& theme{bord::ui::default_theme()};
    TextInput in{};
    in.set_text("\xE4\xB8\xAD\xE6\x96\x87\xE5\xAD\x97");  // three wide glyphs, 6 cells
    {
        CellBuffer b{make(5U)};
        Canvas canvas{b};
        // The cursor (x = width of what is left of it) must stay inside the canvas.
        const std::uint16_t x{in.draw(canvas, theme)};
        CHECK(x == 4U);
        CHECK(at(b, 0U, 0U) == U'文');
        CHECK(at(b, 2U, 0U) == U'字');
    }
    {
        key(in, Key::kHome);
        CellBuffer b{make(5U)};
        Canvas canvas{b};
        CHECK(in.draw(canvas, theme) == 0U);
        CHECK(at(b, 0U, 0U) == U'中');
        key(in, Key::kRight);
        CHECK(in.draw(canvas, theme) == 2U);
    }
    {
        // Mixed é and ASCII in a 4-wide canvas.
        in.set_text("\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9");
        CellBuffer b{make(4U)};
        Canvas canvas{b};
        CHECK(in.draw(canvas, theme) == 3U);
        CHECK(row_text(b) == "\xC3\xA9\xC3\xA9\xC3\xA9 ");
        CHECK(in.cursor() == 10U);
    }
    {
        CellBuffer b{make(1U)};
        Canvas canvas{b};
        CHECK(in.draw(canvas, theme) == 0U);
        CellBuffer none{make(1U)};
        Canvas empty{none, bord::ui::Rect{0U, 0U, 0U, 0U}};
        CHECK(in.draw(empty, theme) == 0U);
    }
}
