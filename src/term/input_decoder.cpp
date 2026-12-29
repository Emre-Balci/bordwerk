#include "bord/term/input_decoder.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bord/term/utf8.hpp"

namespace bord::term {

namespace {

constexpr char kEsc{'\x1B'};
constexpr std::string_view kPasteStart{"\x1B[200~"};
constexpr std::string_view kPasteEnd{"\x1B[201~"};
static_assert(kPasteStart.size() == kPasteEnd.size());
constexpr std::size_t kMaxParams{16U};
constexpr std::uint32_t kParamMax{65535U};

/// The outcome of decoding one item at the start of the buffer.
enum class Step : std::uint8_t {
    kNeedMore,   ///< The item is incomplete: keep the bytes.
    kEvent,      ///< An event was produced.
    kDrop,       ///< The bytes are consumed without an event.
    kPaste,      ///< A paste start was consumed.
    kPasteOver,  ///< A paste end was consumed.
    kOverlong,   ///< The first kMaxSequence bytes of an overlong CSI sequence were consumed; its rest follows.
};

struct Decoded final {
    Step step{Step::kDrop};
    std::size_t length{0U};
    Event event{};
};

[[nodiscard]] Decoded make_event(const Event& e, const std::size_t length) noexcept {
    Decoded d{};
    d.step = Step::kEvent;
    d.length = length;
    d.event = e;
    return d;
}

[[nodiscard]] Decoded make_drop(const std::size_t length) noexcept {
    Decoded d{};
    d.step = Step::kDrop;
    d.length = length;
    return d;
}

[[nodiscard]] Decoded make_wait() noexcept {
    Decoded d{};
    d.step = Step::kNeedMore;
    return d;
}

/// Decodes a plain key (not ESC): a C0 control, ASCII or UTF-8 text. @p mods is added to the event.
[[nodiscard]] Decoded decode_plain(const std::string_view text, const std::uint8_t mods) noexcept {
    const auto b{static_cast<std::uint8_t>(text.front())};
    if (b >= 0x80U) {
        const Utf8Step step{decode_utf8(text)};
        if (step.length == 0U) {
            return make_wait();
        }
        if (step.ch >= char32_t{0x80U} && step.ch < char32_t{0xA0U}) {
            return make_drop(step.length);  // C1 controls are not keys.
        }
        return make_event(Event::char_event(step.ch, mods), step.length);
    }
    if (b == 0x0DU || b == 0x0AU) {
        return make_event(Event::key_event(Key::kEnter, mods), 1U);
    }
    if (b == 0x09U) {
        return make_event(Event::key_event(Key::kTab, mods), 1U);
    }
    if (b == 0x7FU || b == 0x08U) {
        return make_event(Event::key_event(Key::kBackspace, mods), 1U);
    }
    if (b == 0x00U) {
        return make_event(Event::char_event(U' ', static_cast<std::uint8_t>(mods | mod::kCtrl)), 1U);
    }
    if (b <= 0x1AU) {
        const auto letter{static_cast<char32_t>(U'a' + (b - 1U))};
        return make_event(Event::char_event(letter, static_cast<std::uint8_t>(mods | mod::kCtrl)), 1U);
    }
    if (b < 0x20U) {
        return make_drop(1U);  // 0x1B is handled by the caller; 0x1C-0x1F are dropped.
    }
    return make_event(Event::char_event(static_cast<char32_t>(b), mods), 1U);
}

[[nodiscard]] std::uint8_t decode_modifier(const std::uint32_t m) noexcept {
    if (m < 2U) {
        return mod::kNone;
    }
    return static_cast<std::uint8_t>((m - 1U) & 7U);
}

struct Params final {
    std::array<std::uint32_t, kMaxParams> v{};
    std::size_t count{0U};
    bool private_marker{false};  ///< The parameters started with '<', '?', '=' or '>'.
    char marker{'\0'};

    [[nodiscard]] std::uint32_t at(const std::size_t i, const std::uint32_t fallback) const noexcept {
        return (i < count) ? v.at(i) : fallback;
    }
};

[[nodiscard]] bool key_from_final(const char f, Key& key) noexcept {
    switch (f) {
        case 'A': key = Key::kUp; return true;
        case 'B': key = Key::kDown; return true;
        case 'C': key = Key::kRight; return true;
        case 'D': key = Key::kLeft; return true;
        case 'H': key = Key::kHome; return true;
        case 'F': key = Key::kEnd; return true;
        default: return false;
    }
}

[[nodiscard]] bool key_from_tilde(const std::uint32_t n, Key& key) noexcept {
    switch (n) {
        case 1U: case 7U: key = Key::kHome; return true;
        case 4U: case 8U: key = Key::kEnd; return true;
        case 2U: key = Key::kInsert; return true;
        case 3U: key = Key::kDelete; return true;
        case 5U: key = Key::kPageUp; return true;
        case 6U: key = Key::kPageDown; return true;
        case 11U: key = Key::kF1; return true;
        case 12U: key = Key::kF2; return true;
        case 13U: key = Key::kF3; return true;
        case 14U: key = Key::kF4; return true;
        case 15U: key = Key::kF5; return true;
        case 17U: key = Key::kF6; return true;
        case 18U: key = Key::kF7; return true;
        case 19U: key = Key::kF8; return true;
        case 20U: key = Key::kF9; return true;
        case 21U: key = Key::kF10; return true;
        case 23U: key = Key::kF11; return true;
        case 24U: key = Key::kF12; return true;
        default: return false;
    }
}

[[nodiscard]] std::uint16_t to_cell(const std::uint32_t wire) noexcept {
    return static_cast<std::uint16_t>((wire > 0U) ? (wire - 1U) : 0U);
}

[[nodiscard]] Decoded decode_mouse(const Params& p, const char final_byte, const std::size_t length) noexcept {
    if (p.count < 3U) {
        return make_drop(length);
    }
    const std::uint32_t b{p.at(0U, 0U)};
    Event e{};
    e.type = EventType::kMouse;
    e.x = to_cell(p.at(1U, 0U));
    e.y = to_cell(p.at(2U, 0U));
    std::uint8_t mods{mod::kNone};
    if ((b & 4U) != 0U) {
        mods = static_cast<std::uint8_t>(mods | mod::kShift);
    }
    if ((b & 8U) != 0U) {
        mods = static_cast<std::uint8_t>(mods | mod::kAlt);
    }
    if ((b & 16U) != 0U) {
        mods = static_cast<std::uint8_t>(mods | mod::kCtrl);
    }
    e.mods = mods;
    const std::uint32_t low{b & 3U};
    if ((b & 64U) != 0U) {
        if (low > 1U) {
            return make_drop(length);  // Horizontal wheel: not an event of bordwerk.
        }
        e.mouse_action = (low == 0U) ? MouseAction::kWheelUp : MouseAction::kWheelDown;
        return make_event(e, length);
    }
    switch (low) {
        case 0U: e.mouse_button = MouseButton::kLeft; break;
        case 1U: e.mouse_button = MouseButton::kMiddle; break;
        case 2U: e.mouse_button = MouseButton::kRight; break;
        default: e.mouse_button = MouseButton::kNone; break;
    }
    if (final_byte == 'm') {
        e.mouse_action = MouseAction::kRelease;
    } else if ((b & 32U) != 0U) {
        e.mouse_action = (low == 3U) ? MouseAction::kMove : MouseAction::kDrag;
    } else {
        e.mouse_action = MouseAction::kPress;
    }
    return make_event(e, length);
}

[[nodiscard]] Decoded decode_csi_final(const Params& p, const char f, const std::size_t length) noexcept {
    if (p.private_marker) {
        if (p.marker == '<' && (f == 'M' || f == 'm')) {
            return decode_mouse(p, f, length);
        }
        return make_drop(length);
    }
    Key key{Key::kNone};
    if (f == '~') {
        const std::uint32_t n{p.at(0U, 0U)};
        if (n == 200U) {
            Decoded d{};
            d.step = Step::kPaste;
            d.length = length;
            return d;
        }
        if (n == 201U) {
            Decoded d{};
            d.step = Step::kPasteOver;
            d.length = length;
            return d;
        }
        if (!key_from_tilde(n, key)) {
            return make_drop(length);
        }
        return make_event(Event::key_event(key, decode_modifier(p.at(1U, 0U))), length);
    }
    if (f == 'Z') {
        return make_event(Event::key_event(Key::kTab, static_cast<std::uint8_t>(mod::kShift | decode_modifier(p.at(1U, 0U)))),
                          length);
    }
    if ((f == 'I' || f == 'O') && p.count == 0U) {
        Event e{};
        e.type = EventType::kFocus;
        e.focused = (f == 'I');
        return make_event(e, length);
    }
    if (key_from_final(f, key)) {
        return make_event(Event::key_event(key, decode_modifier(p.at(1U, 0U))), length);
    }
    return make_drop(length);
}

/// Accumulates the parameter bytes of a CSI sequence.
struct CsiScanner final {
    Params p{};
    bool in_param{false};
    bool cur_valid{false};  // The current parameter is stored (the first kMaxParams are; later ones are ignored).
    bool sub_param{false};

    void add_digit_or_separator(const std::uint8_t c) noexcept {
        if (!in_param) {
            in_param = true;
            sub_param = false;
            cur_valid = p.count < kMaxParams;
            if (cur_valid) {
                p.v.at(p.count) = 0U;
                ++p.count;
            }
        }
        if (c == 0x3BU) {
            in_param = false;
        } else if (cur_valid && !sub_param) {
            std::uint32_t& value{p.v.at(p.count - 1U)};
            value = std::min((value * 10U) + (c - 0x30U), kParamMax);
        } else {
            // A sub-parameter or a parameter beyond the sixteenth: ignored.
        }
    }

    /// @return false when @p c cannot be part of a CSI sequence (the sequence is aborted).
    [[nodiscard]] bool accept(const std::uint8_t c, const bool first) noexcept {
        if ((c >= 0x30U && c <= 0x39U) || c == 0x3BU) {
            add_digit_or_separator(c);
            return true;
        }
        if (c == 0x3AU) {
            sub_param = true;
            return true;
        }
        if (c >= 0x3CU && c <= 0x3FU) {
            p.private_marker = first;
            p.marker = static_cast<char>(c);
            return first;
        }
        return c >= 0x20U && c <= 0x2FU;  // Intermediate bytes: accepted, the sequence is then unknown.
    }
};

/// Decodes "ESC [" at the start of @p text (at least two bytes).
[[nodiscard]] Decoded decode_csi(const std::string_view text) noexcept {
    CsiScanner scan{};
    const std::size_t limit{std::min(text.size(), InputDecoder::kMaxSequence)};
    for (std::size_t i{2U}; i < limit; ++i) {
        const auto c{static_cast<std::uint8_t>(text.at(i))};
        if (c >= 0x40U && c <= 0x7EU) {
            return decode_csi_final(scan.p, static_cast<char>(c), i + 1U);
        }
        if (!scan.accept(c, i == 2U)) {
            return make_drop(i);  // The offending byte is not eaten: it starts the next item.
        }
    }
    if (text.size() >= InputDecoder::kMaxSequence) {
        Decoded d{make_drop(InputDecoder::kMaxSequence)};
        d.step = Step::kOverlong;
        return d;
    }
    return make_wait();
}

/// Decodes "ESC O" + final at the start of @p text (at least two bytes).
[[nodiscard]] Decoded decode_ss3(const std::string_view text) noexcept {
    if (text.size() < 3U) {
        return make_wait();
    }
    const char f{text.at(2U)};
    if (static_cast<std::uint8_t>(f) < 0x20U) {
        return make_drop(2U);  // Alt+O: the byte after it is not eaten, it may start a sequence.
    }
    Key key{Key::kNone};
    switch (f) {
        case 'P': return make_event(Event::key_event(Key::kF1), 3U);
        case 'Q': return make_event(Event::key_event(Key::kF2), 3U);
        case 'R': return make_event(Event::key_event(Key::kF3), 3U);
        case 'S': return make_event(Event::key_event(Key::kF4), 3U);
        default: break;
    }
    if (key_from_final(f, key)) {
        return make_event(Event::key_event(key), 3U);
    }
    return make_drop(3U);
}

/// Decodes whatever starts @p text (not empty).
[[nodiscard]] Decoded decode_one(const std::string_view text) noexcept {
    if (text.front() != kEsc) {
        return decode_plain(text, mod::kNone);
    }
    if (text.size() < 2U) {
        return make_wait();
    }
    const char c{text.at(1U)};
    if (c == kEsc) {
        return make_event(Event::key_event(Key::kEscape), 1U);
    }
    if (c == '[') {
        return decode_csi(text);
    }
    if (c == 'O') {
        return decode_ss3(text);
    }
    Decoded d{decode_plain(text.substr(1U), mod::kAlt)};
    if (d.step != Step::kNeedMore) {
        d.length += 1U;
    }
    return d;
}

/// @return true when @p text (not empty) is nothing but whole sequences that are events: keys that are no text, the
/// mouse. A paste may hold such a sequence, but not without text around it.
[[nodiscard]] bool only_sequences(const std::string_view text) noexcept {
    std::size_t pos{0U};
    for (std::size_t guard{0U}; (guard < text.size()) && (pos < text.size()); ++guard) {
        const std::string_view rest{text.substr(pos)};
        const Decoded d{(rest.front() == kEsc) ? decode_one(rest) : make_wait()};
        if (d.step != Step::kEvent) {
            return false;
        }
        pos += d.length;
    }
    return true;
}

/// @return true when more bytes could make a paste marker of @p text (not empty).
[[nodiscard]] bool begins_marker(const std::string_view text) noexcept {
    return (text == kPasteStart.substr(0U, text.size())) || (text == kPasteEnd.substr(0U, text.size()));
}

void append_capped(std::string& paste, const std::string_view bytes) noexcept {
    const std::size_t room{(paste.size() < kMaxPasteBytes) ? (kMaxPasteBytes - paste.size()) : 0U};
    paste.append(bytes.substr(0U, std::min(room, bytes.size())));
}

/// Skips the rest of an overlong CSI sequence at the start of @p text: parameter and intermediate bytes, then the
/// final byte. @p done is set when the sequence ended (at its final byte, or before a byte no CSI sequence holds,
/// which is not consumed). @return the number of bytes consumed.
[[nodiscard]] std::size_t skip_csi_rest(const std::string_view text, bool& done) noexcept {
    done = false;
    for (std::size_t i{0U}; i < text.size(); ++i) {
        const auto c{static_cast<std::uint8_t>(text.at(i))};
        if (c >= 0x40U && c <= 0x7EU) {
            done = true;
            return i + 1U;
        }
        if (c < 0x20U || c > 0x3FU) {
            done = true;
            return i;
        }
    }
    return text.size();
}

[[nodiscard]] Event paste_event(std::string& paste) noexcept {
    Event e{};
    e.type = EventType::kPaste;
    e.text = std::move(paste);
    paste.clear();
    return e;
}

}  // namespace

bool InputDecoder::ambiguous() const noexcept {
    return (paste_state_ != PasteState::kOpen) &&
           ((pending_ == std::string_view{"\x1B"}) || (pending_ == std::string_view{"\x1B["}) ||
            (pending_ == std::string_view{"\x1BO"}));
}

std::size_t InputDecoder::take_paste(const std::string_view text, std::vector<Event>& out) noexcept {
    const std::size_t at{text.find(kPasteEnd)};
    if (at != std::string_view::npos) {
        append_capped(paste_, text.substr(0U, at));
        out.push_back(paste_event(paste_));
        paste_state_ = PasteState::kNone;
        return at + kPasteEnd.size();
    }
    // Keep the longest tail that could be the start of the end marker.
    std::size_t keep{std::min(text.size(), kPasteEnd.size() - 1U)};
    while (keep > 0U && text.substr(text.size() - keep) != kPasteEnd.substr(0U, keep)) {
        --keep;
    }
    append_capped(paste_, text.substr(0U, text.size() - keep));
    return text.size() - keep;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity): one loop over the bytes with a branch per kind of item
void InputDecoder::feed(const std::string_view bytes, std::vector<Event>& out) noexcept {
    if (bytes.empty()) {
        return;
    }
    flushed_ = false;
    if ((paste_state_ == PasteState::kDropping) && only_sequences(bytes)) {
        paste_state_ = PasteState::kNone;  // The user: the end marker was lost.
        pending_.clear();
    }
    if (!given_up_.empty()) {
        // The rest of a marker that flush() did not wait for is not typed, nor is the text of the paste after it. ESC and
        // '[' alone may be two keys, though.
        const std::string_view rest{bytes.substr(0U, kPasteStart.size() - given_up_.size())};
        const std::string marker{given_up_ + std::string{rest}};
        if ((marker.size() > 2U) && begins_marker(marker)) {
            pending_ = given_up_;
        }
        given_up_.clear();
    }
    pending_.append(bytes);
    const std::string_view buf{pending_};
    std::size_t pos{0U};
    // Every iteration consumes at least one byte or leaves the loop, so buf.size() bounds it.
    for (std::size_t guard{0U}; guard <= buf.size() && pos < buf.size(); ++guard) {
        const std::string_view rest{buf.substr(pos)};
        if (skip_csi_) {
            bool done{false};
            pos += skip_csi_rest(rest, done);
            skip_csi_ = !done;
            continue;
        }
        if (paste_state_ == PasteState::kOpen) {
            pos += take_paste(rest, out);
            if (paste_state_ == PasteState::kOpen) {
                break;  // The paste goes on.
            }
            continue;
        }
        const Decoded d{decode_one(rest)};
        if (d.step == Step::kNeedMore) {
            break;
        }
        pos += d.length;
        if (d.step == Step::kEvent) {
            if (paste_state_ == PasteState::kNone) {  // Else it is the rest of a paste, whatever it looks like.
                out.push_back(d.event);
            }
        } else if (d.step == Step::kPaste) {
            paste_state_ = PasteState::kOpen;
            paste_.clear();
        } else if (d.step == Step::kPasteOver) {
            paste_state_ = PasteState::kNone;
        } else if (d.step == Step::kOverlong) {
            skip_csi_ = true;
        } else {
            // Dropped.
        }
    }
    pending_.erase(0U, pos);
}

void InputDecoder::flush(std::vector<Event>& out) noexcept {
    flushed_ = true;
    skip_csi_ = false;
    if (paste_state_ == PasteState::kOpen) {
        append_capped(paste_, pending_);
        out.push_back(paste_event(paste_));
        paste_state_ = PasteState::kDropping;  // pending_ stays: it may be the first half of the end marker.
        return;
    }
    if (pending_ == std::string_view{"\x1B"}) {
        out.push_back(Event::key_event(Key::kEscape));
        paste_state_ = PasteState::kNone;  // The user, not the rest of a paste.
    }
    if (paste_state_ == PasteState::kNone) {
        if (!pending_.empty() && begins_marker(pending_)) {
            given_up_ = pending_;
        }
        pending_.clear();
    }
}

}  // namespace bord::term
