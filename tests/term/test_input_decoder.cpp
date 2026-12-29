#include "test_framework.hpp"

// Tests of bord/term/input_decoder.hpp.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "bord/term/event.hpp"
#include "bord/term/input_decoder.hpp"

using bord::term::Event;
using bord::term::EventType;
using bord::term::InputDecoder;
using bord::term::Key;
using bord::term::MouseAction;
using bord::term::MouseButton;
namespace mod = bord::term::mod;

namespace {

constexpr std::string_view kEscS{"\x1B"};

bool same(const Event& a, const Event& b) {
    return a.type == b.type && a.key == b.key && a.ch == b.ch && a.mods == b.mods &&
           a.mouse_action == b.mouse_action && a.mouse_button == b.mouse_button && a.x == b.x && a.y == b.y &&
           a.focused == b.focused && a.text == b.text;
}

bool same(const std::vector<Event>& a, const std::vector<Event>& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i{0U}; i < a.size(); ++i) {
        if (!same(a.at(i), b.at(i))) {
            return false;
        }
    }
    return true;
}

std::vector<Event> decode_all(const std::string_view bytes) {
    InputDecoder d;
    std::vector<Event> out;
    d.feed(bytes, out);
    d.flush(out);
    return out;
}

std::vector<Event> decode_split(const std::string_view bytes) {
    InputDecoder d;
    std::vector<Event> out;
    for (const char c : bytes) {
        d.feed(std::string_view{&c, 1U}, out);
    }
    d.flush(out);
    return out;
}

Event key(const Key k, const std::uint8_t m = mod::kNone) { return Event::key_event(k, m); }
Event chr(const char32_t c, const std::uint8_t m = mod::kNone) { return Event::char_event(c, m); }

Event mouse(const MouseAction a, const MouseButton b, const std::uint16_t x, const std::uint16_t y,
            const std::uint8_t m = mod::kNone) {
    Event e{};
    e.type = EventType::kMouse;
    e.mouse_action = a;
    e.mouse_button = b;
    e.x = x;
    e.y = y;
    e.mods = m;
    return e;
}

Event focus(const bool in) {
    Event e{};
    e.type = EventType::kFocus;
    e.focused = in;
    return e;
}

Event paste(const std::string& text) {
    Event e{};
    e.type = EventType::kPaste;
    e.text = text;
    return e;
}

struct Case final {
    std::string input;
    std::vector<Event> expected;
};

// Checks a table both whole and split byte by byte.
void run(const std::vector<Case>& cases) {
    for (const Case& c : cases) {
        CHECK(same(decode_all(c.input), c.expected));
        CHECK(same(decode_split(c.input), c.expected));
    }
}

// No byte for as long as the caller waits: what is pending ends.
void silence(InputDecoder& d, std::vector<Event>& out) {
    if (d.pending()) {
        d.flush(out);
    }
}

}  // namespace

TEST_CASE(input_text_and_controls) {
    run({
        {"a", {chr(U'a')}},
        {"Hi!", {chr(U'H'), chr(U'i'), chr(U'!')}},
        {"\xC3\xA9\xE4\xB8\xAD\xF0\x9F\x98\x80", {chr(char32_t{0xE9U}), chr(char32_t{0x4E2DU}), chr(char32_t{0x1F600U})}},
        {"\x80", {chr(char32_t{0xFFFDU})}},
        {"\xC0\x80", {chr(char32_t{0xFFFDU}), chr(char32_t{0xFFFDU})}},
        {"\r", {key(Key::kEnter)}},
        {"\n", {key(Key::kEnter)}},
        {"\t", {key(Key::kTab)}},
        {"\x7F", {key(Key::kBackspace)}},
        {"\x08", {key(Key::kBackspace)}},
        {std::string(1U, '\0'), {chr(U' ', mod::kCtrl)}},
        {"\x01", {chr(U'a', mod::kCtrl)}},
        {"\x03", {chr(U'c', mod::kCtrl)}},
        {"\x1A", {chr(U'z', mod::kCtrl)}},
        {"\x1C\x1D\x1E\x1F", {}},
        {"a\x1Cz", {chr(U'a'), chr(U'z')}},
    });
}

TEST_CASE(input_escape_and_alt) {
    run({
        {"\x1B" "x", {chr(U'x', mod::kAlt)}},
        {"\x1B" "X", {chr(U'X', mod::kAlt)}},
        {"\x1B\x01", {chr(U'a', mod::kCtrl | mod::kAlt)}},
        {"\x1B\r", {key(Key::kEnter, mod::kAlt)}},
        {"\x1B\x7F", {key(Key::kBackspace, mod::kAlt)}},
        {"\x1B\xC3\xA9", {chr(char32_t{0xE9U}, mod::kAlt)}},
        {"\x1B\x1C", {}},
        {"\x1B\x1B", {key(Key::kEscape), key(Key::kEscape)}},
        {"\x1B\x1B" "x", {key(Key::kEscape), chr(U'x', mod::kAlt)}},
        {"\x1B\x1B[A", {key(Key::kEscape), key(Key::kUp)}},
    });
}

TEST_CASE(input_lone_escape_is_pending_until_flush) {
    InputDecoder d;
    std::vector<Event> out;
    CHECK(!d.pending());
    d.feed(kEscS, out);
    CHECK(out.empty());
    CHECK(d.pending());
    d.flush(out);
    CHECK(out.size() == 1U);
    CHECK(same(out, {key(Key::kEscape)}));
    CHECK(!d.pending());

    out.clear();
    d.feed("\x1B[", out);
    CHECK(d.pending());
    d.flush(out);  // ESC + an incomplete sequence is dropped.
    CHECK(out.empty());
    CHECK(!d.pending());

    d.feed("\x1B" "x", out);
    CHECK(out.size() == 1U);
    CHECK(!d.pending());
}

TEST_CASE(input_esc_esc_keeps_second_pending) {
    InputDecoder d;
    std::vector<Event> out;
    d.feed("\x1B\x1B", out);
    CHECK(same(out, {key(Key::kEscape)}));
    CHECK(d.pending());
    d.feed("[B", out);
    CHECK(same(out, {key(Key::kEscape), key(Key::kDown)}));
}

TEST_CASE(input_cursor_and_editing_keys) {
    run({
        {"\x1B[A", {key(Key::kUp)}},
        {"\x1B[B", {key(Key::kDown)}},
        {"\x1B[C", {key(Key::kRight)}},
        {"\x1B[D", {key(Key::kLeft)}},
        {"\x1B[H", {key(Key::kHome)}},
        {"\x1B[F", {key(Key::kEnd)}},
        {"\x1B[Z", {key(Key::kTab, mod::kShift)}},
        {"\x1B[1~", {key(Key::kHome)}},
        {"\x1B[7~", {key(Key::kHome)}},
        {"\x1B[4~", {key(Key::kEnd)}},
        {"\x1B[8~", {key(Key::kEnd)}},
        {"\x1B[2~", {key(Key::kInsert)}},
        {"\x1B[3~", {key(Key::kDelete)}},
        {"\x1B[5~", {key(Key::kPageUp)}},
        {"\x1B[6~", {key(Key::kPageDown)}},
        {"\x1B[11~", {key(Key::kF1)}},
        {"\x1B[12~", {key(Key::kF2)}},
        {"\x1B[13~", {key(Key::kF3)}},
        {"\x1B[14~", {key(Key::kF4)}},
        {"\x1B[15~", {key(Key::kF5)}},
        {"\x1B[17~", {key(Key::kF6)}},
        {"\x1B[18~", {key(Key::kF7)}},
        {"\x1B[19~", {key(Key::kF8)}},
        {"\x1B[20~", {key(Key::kF9)}},
        {"\x1B[21~", {key(Key::kF10)}},
        {"\x1B[23~", {key(Key::kF11)}},
        {"\x1B[24~", {key(Key::kF12)}},
        {"\x1BOP", {key(Key::kF1)}},
        {"\x1BOQ", {key(Key::kF2)}},
        {"\x1BOR", {key(Key::kF3)}},
        {"\x1BOS", {key(Key::kF4)}},
        {"\x1BOA", {key(Key::kUp)}},
        {"\x1BOB", {key(Key::kDown)}},
        {"\x1BOC", {key(Key::kRight)}},
        {"\x1BOD", {key(Key::kLeft)}},
        {"\x1BOH", {key(Key::kHome)}},
        {"\x1BOF", {key(Key::kEnd)}},
        {"\x1B[A\x1B[B", {key(Key::kUp), key(Key::kDown)}},
    });
}

TEST_CASE(input_modifier_parameters) {
    run({
        {"\x1B[1;2A", {key(Key::kUp, mod::kShift)}},
        {"\x1B[1;3A", {key(Key::kUp, mod::kAlt)}},
        {"\x1B[1;5A", {key(Key::kUp, mod::kCtrl)}},
        {"\x1B[1;6D", {key(Key::kLeft, mod::kCtrl | mod::kShift)}},
        {"\x1B[1;8C", {key(Key::kRight, mod::kCtrl | mod::kShift | mod::kAlt)}},
        {"\x1B[1;9C", {key(Key::kRight)}},  // Meta alone is ignored.
        {"\x1B[1;13C", {key(Key::kRight, mod::kCtrl)}},
        {"\x1B[3;2~", {key(Key::kDelete, mod::kShift)}},
        {"\x1B[5;5~", {key(Key::kPageUp, mod::kCtrl)}},
        {"\x1B[15;3~", {key(Key::kF5, mod::kAlt)}},
        {"\x1B[1;5H", {key(Key::kHome, mod::kCtrl)}},
        {"\x1B[1;2Z", {key(Key::kTab, mod::kShift)}},
    });
}

TEST_CASE(input_focus_events) {
    run({
        {"\x1B[I", {focus(true)}},
        {"\x1B[O", {focus(false)}},
        {"a\x1B[Ib", {chr(U'a'), focus(true), chr(U'b')}},
    });
}

TEST_CASE(input_unknown_sequences_are_dropped_whole) {
    run({
        {"\x1B[99ztext", {chr(U't'), chr(U'e'), chr(U'x'), chr(U't')}},
        {"\x1B[?1;2cX", {chr(U'X')}},
        {"\x1B[25~X", {chr(U'X')}},
        {"\x1B[201~X", {chr(U'X')}},
        {"\x1BOzX", {chr(U'X')}},
        {"\x1B[1;2;3;4;5;6;7;8;9;10;11;12;13;14;15;16;17;18;19Q!", {chr(U'!')}},
        {"\x1B[ qY", {chr(U'Y')}},
        {"\x1B[1\x01x", {chr(U'a', mod::kCtrl), chr(U'x')}},  // A control byte aborts the sequence.
    });
}

TEST_CASE(input_parameters_are_clamped) {
    run({
        {"\x1B[99999999999;5A", {key(Key::kUp, mod::kCtrl)}},
        {"\x1B[1;99999999999A", {key(Key::kUp, mod::kAlt | mod::kCtrl)}},  // 65535 - 1 = 0xFFFE.
        {"\x1B[<0;99999999;70000M", {mouse(MouseAction::kPress, MouseButton::kLeft, 65534U, 65534U)}},
        {"\x1B[1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1A", {key(Key::kUp)}},
    });
}

TEST_CASE(input_mouse_buttons) {
    run({
        {"\x1B[<0;1;1M", {mouse(MouseAction::kPress, MouseButton::kLeft, 0U, 0U)}},
        {"\x1B[<1;10;5M", {mouse(MouseAction::kPress, MouseButton::kMiddle, 9U, 4U)}},
        {"\x1B[<2;120;40M", {mouse(MouseAction::kPress, MouseButton::kRight, 119U, 39U)}},
        {"\x1B[<0;10;5m", {mouse(MouseAction::kRelease, MouseButton::kLeft, 9U, 4U)}},
        {"\x1B[<2;10;5m", {mouse(MouseAction::kRelease, MouseButton::kRight, 9U, 4U)}},
        {"\x1B[<0;0;0M", {mouse(MouseAction::kPress, MouseButton::kLeft, 0U, 0U)}},  // Saturates at 0.
        {"\x1B[<32;3;4M", {mouse(MouseAction::kDrag, MouseButton::kLeft, 2U, 3U)}},
        {"\x1B[<34;3;4M", {mouse(MouseAction::kDrag, MouseButton::kRight, 2U, 3U)}},
        {"\x1B[<35;3;4M", {mouse(MouseAction::kMove, MouseButton::kNone, 2U, 3U)}},
    });
}

TEST_CASE(input_mouse_wheel_and_modifiers) {
    run({
        {"\x1B[<64;5;6M", {mouse(MouseAction::kWheelUp, MouseButton::kNone, 4U, 5U)}},
        {"\x1B[<65;5;6M", {mouse(MouseAction::kWheelDown, MouseButton::kNone, 4U, 5U)}},
        {"\x1B[<68;5;6M", {mouse(MouseAction::kWheelUp, MouseButton::kNone, 4U, 5U, mod::kShift)}},
        {"\x1B[<0;1;1M", {mouse(MouseAction::kPress, MouseButton::kLeft, 0U, 0U)}},
        {"\x1B[<4;2;2M", {mouse(MouseAction::kPress, MouseButton::kLeft, 1U, 1U, mod::kShift)}},
        {"\x1B[<8;2;2M", {mouse(MouseAction::kPress, MouseButton::kLeft, 1U, 1U, mod::kAlt)}},
        {"\x1B[<16;2;2M", {mouse(MouseAction::kPress, MouseButton::kLeft, 1U, 1U, mod::kCtrl)}},
        {"\x1B[<28;2;2M", {mouse(MouseAction::kPress, MouseButton::kLeft, 1U, 1U, mod::kCtrl | mod::kAlt | mod::kShift)}},
        {"\x1B[<80;2;2M", {mouse(MouseAction::kWheelUp, MouseButton::kNone, 1U, 1U, mod::kCtrl)}},
        {"\x1B[<36;2;2M", {mouse(MouseAction::kDrag, MouseButton::kLeft, 1U, 1U, mod::kShift)}},
        {"\x1B[<0;2M", {}},  // Too few parameters.
        {"\x1B[<66;2;2M", {}},  // Horizontal wheel.
    });
}

TEST_CASE(input_bracketed_paste) {
    run({
        {"\x1B[200~hello\x1B[201~", {paste("hello")}},
        {"\x1B[200~\x1B[201~", {paste("")}},
        {"a\x1B[200~x\ry\x1B[A\xC3\x1B[201~b", {chr(U'a'), paste("x\ry\x1B[A\xC3"), chr(U'b')}},
        {"\x1B[200~a\x1B[201~\x1B[200~b\x1B[201~", {paste("a"), paste("b")}},
        {"\x1B[200~a\x1B[20x\x1B[201~", {paste("a\x1B[20x")}},
        {"\x1B[200~a\x03" "b\x1B[201~", {paste("a\x03" "b")}},  // Not Ctrl+C, however it is split.
        {"\x1BO\x1B[200~d\r\x1B[201~", {paste("d\r")}},  // Alt+O does not eat the start of what follows.
    });
}

TEST_CASE(input_paste_end_marker_split_across_feeds) {
    const std::string full{"\x1B[200~abc\x1B[201~z"};
    for (std::size_t cut{1U}; cut < full.size(); ++cut) {
        InputDecoder d;
        std::vector<Event> out;
        d.feed(std::string_view{full}.substr(0U, cut), out);
        d.feed(std::string_view{full}.substr(cut), out);
        CHECK(same(out, {paste("abc"), chr(U'z')}));
        CHECK(!d.pending());
    }
}

TEST_CASE(input_paste_is_cut_at_the_limit) {
    InputDecoder d;
    std::vector<Event> out;
    d.feed("\x1B[200~", out);
    const std::string chunk(65536U, 'x');
    for (std::size_t i{0U}; i < (bord::term::kMaxPasteBytes / chunk.size()) + 3U; ++i) {
        d.feed(chunk, out);
    }
    CHECK(out.empty());
    CHECK(d.pending());
    d.feed("\x1B[201~q", out);
    REQUIRE(out.size() == 2U);
    CHECK(out.at(0U).type == EventType::kPaste);
    CHECK(out.at(0U).text.size() == static_cast<std::size_t>(bord::term::kMaxPasteBytes));
    CHECK(same(out.at(1U), chr(U'q')));
}

TEST_CASE(input_unterminated_paste_is_delivered_by_flush) {
    InputDecoder d;
    std::vector<Event> out;
    d.feed("\x1B[200~abc\x1B[2", out);
    CHECK(out.empty());
    CHECK(d.pending());
    d.flush(out);
    CHECK(same(out, {paste("abc\x1B[2")}));
    CHECK(!d.pending());
}

// Wherever a paste pauses, once or twice, and for how long: its text never becomes keys.
TEST_CASE(input_paste_may_pause_anywhere) {
    const std::string full{"\x1B[200~d\ry\x1B[201~z"};
    constexpr std::size_t kMarker{6U};
    for (std::size_t first{1U}; first < full.size(); ++first) {
        for (std::size_t second{first}; second < full.size(); ++second) {
            if ((first < second) && (second < kMarker)) {
                continue;  // both within the start marker: its middle is typed then, as the keys it looks like
            }
            InputDecoder d;
            std::vector<Event> out;
            d.feed(std::string_view{full}.substr(0U, first), out);
            silence(d, out);
            d.feed(std::string_view{full}.substr(first, second - first), out);
            silence(d, out);
            d.feed(std::string_view{full}.substr(second), out);
            CHECK(!d.pending());
            CHECK(!d.pasting());
            // Beside the paste: an Escape where the silence came after an ESC, and at last the key after the paste.
            std::size_t pastes{0U};
            std::vector<Event> keys;
            for (const Event& e : out) {
                if (e.type == EventType::kPaste) {
                    ++pastes;
                } else {
                    keys.push_back(e);
                }
            }
            CHECK(pastes == 1U);
            REQUIRE(!keys.empty());
            CHECK(same(keys.back(), chr(U'z')));
            keys.pop_back();
            for (const Event& e : keys) {
                CHECK(same(e, key(Key::kEscape)));
            }
        }
    }
}

// A paste that broke off and whose end marker never comes: its rest is dropped, however late, until something comes
// that is no text: that is the user or the next paste.
TEST_CASE(input_rest_of_a_broken_paste_is_dropped) {
    struct End final {
        std::string input;
        std::vector<Event> expected;
    };
    const std::vector<End> ends{
        {"\x1B[B", {key(Key::kDown)}},
        {"\x1BOP", {key(Key::kF1)}},
        {"\x1B[<0;2;3M", {mouse(MouseAction::kPress, MouseButton::kLeft, 1U, 2U)}},
        {"\x1B[B\x1B[B\x1B[B", {key(Key::kDown), key(Key::kDown), key(Key::kDown)}},  // a key held down
        {"\x1B[200~def\x1B[201~", {paste("def")}},
        {"\x1B[201~", {}},
    };
    for (const End& end : ends) {
        InputDecoder d;
        std::vector<Event> out;
        d.feed("\x1B[200~abc", out);
        d.flush(out);
        CHECK(same(out, {paste("abc")}));
        out.clear();
        // Silence between any two of these does not end it, nor does a sequence with text around it: some terminals
        // leave ESC in what they paste. The last two are one sequence.
        for (const std::string_view text : {"d", "\r", "\x7F\x03", "\x1B[31mred", "\xC3\xA9", "\x1B[Bd\r", "d\x1B[B",
                                            "\033d\r", "\x1B[3", "1mred"}) {
            d.feed(text, out);
            silence(d, out);
            CHECK(d.pasting());
            CHECK(!d.pending());
        }
        CHECK(out.empty());
        d.feed(end.input, out);
        d.feed("j", out);
        std::vector<Event> expected{end.expected};
        expected.push_back(chr(U'j'));
        CHECK(same(out, expected));
        CHECK(!d.pasting());
    }

    // A lone ESC is the Escape key as at any other time, unless the rest of the end marker follows.
    for (const bool marker : {false, true}) {
        InputDecoder d;
        std::vector<Event> out;
        d.feed("\x1B[200~abc", out);
        d.flush(out);
        out.clear();
        d.feed(kEscS, out);
        CHECK(d.pending());
        CHECK(d.ambiguous());
        d.flush(out);
        CHECK(same(out, {key(Key::kEscape)}));
        CHECK(!d.pasting());
        d.feed(marker ? "[201~j" : "j", out);
        CHECK(same(out, {key(Key::kEscape), chr(U'j')}));
    }
}

// How long the caller waits before flush(): not for long only where a key may be complete.
TEST_CASE(input_tells_what_may_be_a_whole_key) {
    const InputDecoder idle;
    CHECK(!idle.pending());
    CHECK(!idle.pasting());
    for (const std::string_view text : {"\x1B", "\x1B[", "\x1BO"}) {
        InputDecoder d;
        std::vector<Event> out;
        d.feed(text, out);
        CHECK(d.pending());
        CHECK(d.ambiguous());
    }
    const std::string overlong{"\x1B[" + std::string(InputDecoder::kMaxSequence, '1')};
    for (const std::string& text : {std::string{"\x1B[2"}, std::string{"\x1B[200"}, std::string{"\x1B[1;5"},
                                    std::string{"\x1B[200~"}, std::string{"\x1B[200~a\x1B"}, std::string{"\xC3"},
                                    overlong}) {
        InputDecoder d;
        std::vector<Event> out;
        d.feed(text, out);
        CHECK(out.empty());
        CHECK(d.pending());
        CHECK(!d.ambiguous());
    }
}

TEST_CASE(input_incomplete_utf8_and_csi_stay_pending) {
    InputDecoder d;
    std::vector<Event> out;
    d.feed("\xE4\xB8", out);
    CHECK(out.empty());
    CHECK(d.pending());
    d.feed("\xAD", out);
    CHECK(same(out, {chr(char32_t{0x4E2DU})}));
    CHECK(!d.pending());

    out.clear();
    d.feed("\x1B[1;", out);
    CHECK(d.pending());
    d.feed("5A", out);
    CHECK(same(out, {key(Key::kUp, mod::kCtrl)}));

    out.clear();
    d.feed("\x1BO", out);
    CHECK(d.pending());
    d.feed("P", out);
    CHECK(same(out, {key(Key::kF1)}));
}

TEST_CASE(input_overlong_sequence_is_dropped) {
    InputDecoder d;
    std::vector<Event> out;
    std::string seq{"\x1B["};
    seq.append(InputDecoder::kMaxSequence + 10U, '1');
    seq.append("~x");
    d.feed(seq, out);
    // The whole sequence is dropped, up to and including its final byte; what follows is decoded.
    CHECK(same(out, {chr(U'x')}));
    CHECK(!d.pending());
    out.clear();
    d.feed("\x1B[A", out);
    CHECK(same(out, {key(Key::kUp)}));

    // Fed a byte at a time: nothing leaks while the sequence goes on, and its final byte ends it.
    InputDecoder d2;
    std::vector<Event> out2;
    for (std::size_t i{0U}; i < InputDecoder::kMaxSequence * 3U; ++i) {
        d2.feed(i == 0U ? "\x1B[" : "1", out2);
    }
    CHECK(out2.empty());
    CHECK(d2.pending());
    d2.feed("Ab", out2);
    CHECK(same(out2, {chr(U'b')}));
    CHECK(!d2.pending());

    // A byte no CSI sequence holds ends the skipping and is decoded itself.
    InputDecoder d3;
    std::vector<Event> out3;
    std::string seq3{"\x1B["};
    seq3.append(InputDecoder::kMaxSequence, ';');
    seq3.push_back('\r');
    d3.feed(seq3, out3);
    CHECK(same(out3, {key(Key::kEnter)}));

    // flush() ends the skipping: a later key is decoded.
    InputDecoder d4;
    std::vector<Event> out4;
    std::string seq4{"\x1B["};
    seq4.append(InputDecoder::kMaxSequence, '2');
    d4.feed(seq4, out4);
    CHECK(d4.pending());
    d4.flush(out4);
    CHECK(!d4.pending());
    d4.feed("q", out4);
    CHECK(same(out4, {chr(U'q')}));
}
