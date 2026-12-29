#include "bord/ui/text_input.hpp"

#include <algorithm>
#include <cstddef>

#include "bord/term/utf8.hpp"
#include "bord/ui/text.hpp"

namespace bord::ui {

namespace {

[[nodiscard]] bool is_continuation(const char c) noexcept {
    return (static_cast<std::uint8_t>(c) & 0xC0U) == 0x80U;
}

/// The code point boundary before @p pos.
[[nodiscard]] std::size_t prev_boundary(const std::string& text, std::size_t pos) noexcept {
    if (pos > 0U) {
        --pos;
        while ((pos > 0U) && is_continuation(text[pos])) {
            --pos;
        }
    }
    return pos;
}

/// The code point boundary after @p pos.
[[nodiscard]] std::size_t next_boundary(const std::string& text, const std::size_t pos) noexcept {
    if (pos >= text.size()) {
        return text.size();
    }
    const term::Utf8Step step{term::decode_utf8(std::string_view{text}.substr(pos))};
    const std::size_t len{(step.length == 0U) ? std::size_t{1U} : std::size_t{step.length}};
    return std::min(pos + len, text.size());
}

/// The longest prefix of @p text, on a code point boundary, that is at most @p room bytes.
[[nodiscard]] std::string_view cut_bytes(const std::string_view text, const std::size_t room) noexcept {
    if (text.size() <= room) {
        return text;
    }
    std::size_t end{room};
    while ((end > 0U) && is_continuation(text[end])) {
        --end;
    }
    return text.substr(0U, end);
}

[[nodiscard]] bool printable(const char32_t ch) noexcept {
    return (ch >= 0x20U) && (ch != 0x7FU) && !((ch >= 0x80U) && (ch < 0xA0U));
}

}  // namespace

void TextInput::set_text(const std::string_view text) noexcept {
    text_.assign(cut_bytes(text, max_bytes_));
    cursor_ = text_.size();
    scroll_ = 0U;
}

namespace {

InputResult insert_text(std::string& text, std::size_t& cursor, const std::size_t max_bytes,
                        const std::string_view s) noexcept {
    const std::size_t room{(text.size() < max_bytes) ? (max_bytes - text.size()) : 0U};
    const std::string_view part{cut_bytes(s, room)};
    text.insert(cursor, part);
    cursor += part.size();
    return part.empty() ? InputResult::kHandled : InputResult::kChanged;
}

InputResult erase_range(std::string& text, std::size_t& cursor, const std::size_t from, const std::size_t to) noexcept {
    if (from >= to) {
        return InputResult::kHandled;
    }
    text.erase(from, to - from);
    cursor = from;
    return InputResult::kChanged;
}

InputResult paste_text(std::string& text, std::size_t& cursor, const std::size_t max_bytes,
                       const std::string& pasted) noexcept {
    std::string clean{};
    clean.reserve(pasted.size());
    for (const char c : pasted) {
        if ((c != '\r') && (c != '\n')) {
            clean.push_back(c);
        }
    }
    return insert_text(text, cursor, max_bytes, clean);
}

/// Ctrl+A/E/U/K/W.
InputResult ctrl_chord(std::string& text, std::size_t& cursor, const char32_t ch) noexcept {
    InputResult result{InputResult::kIgnored};
    if (ch == U'a') {
        cursor = 0U;
        result = InputResult::kHandled;
    } else if (ch == U'e') {
        cursor = text.size();
        result = InputResult::kHandled;
    } else if (ch == U'u') {
        result = erase_range(text, cursor, 0U, cursor);
    } else if (ch == U'k') {
        result = erase_range(text, cursor, cursor, text.size());
    } else if (ch == U'w') {
        std::size_t start{cursor};
        while ((start > 0U) && (text[start - 1U] == ' ')) {
            --start;
        }
        while ((start > 0U) && (text[start - 1U] != ' ')) {
            --start;
        }
        result = erase_range(text, cursor, start, cursor);
    } else {
        // Other Ctrl chords are left to the caller.
    }
    return result;
}

/// Cursor movement and deletion keys; kIgnored for any other key.
InputResult edit_key(std::string& text, std::size_t& cursor, const term::Key key) noexcept {
    InputResult result{InputResult::kHandled};
    if (key == term::Key::kLeft) {
        cursor = prev_boundary(text, cursor);
    } else if (key == term::Key::kRight) {
        cursor = next_boundary(text, cursor);
    } else if (key == term::Key::kHome) {
        cursor = 0U;
    } else if (key == term::Key::kEnd) {
        cursor = text.size();
    } else if (key == term::Key::kBackspace) {
        result = erase_range(text, cursor, prev_boundary(text, cursor), cursor);
    } else if (key == term::Key::kDelete) {
        result = erase_range(text, cursor, cursor, next_boundary(text, cursor));
    } else {
        result = InputResult::kIgnored;
    }
    return result;
}

}  // namespace

InputResult TextInput::handle(const term::Event& event) noexcept {
    InputResult result{InputResult::kIgnored};
    if (event.type == term::EventType::kPaste) {
        result = paste_text(text_, cursor_, max_bytes_, event.text);
    } else if (event.type == term::EventType::kKey) {
        const bool ctrl{(event.mods & term::mod::kCtrl) != 0U};
        const bool alt{(event.mods & term::mod::kAlt) != 0U};
        if (event.key == term::Key::kEnter) {
            result = InputResult::kSubmitted;
        } else if (event.key == term::Key::kEscape) {
            result = InputResult::kCancelled;
        } else if (event.key != term::Key::kChar) {
            result = edit_key(text_, cursor_, event.key);
        } else if (ctrl && !alt) {
            result = ctrl_chord(text_, cursor_, event.ch);
        } else if (!ctrl && !alt && printable(event.ch)) {
            std::string encoded{};
            term::append_utf8(event.ch, encoded);
            result = insert_text(text_, cursor_, max_bytes_, encoded);
        } else {
            // Alt chords and control characters are left to the caller.
        }
    } else {
        // Not a key or paste event.
    }
    return result;
}

std::uint16_t TextInput::draw(Canvas& canvas, const Theme& theme, const std::string_view placeholder) noexcept {
    const std::size_t width{canvas.width()};
    if ((width == 0U) || (canvas.height() == 0U)) {
        return 0U;
    }
    if (text_.empty()) {
        scroll_ = 0U;
        canvas.text(0U, 0U, fit_text(placeholder, canvas.width()), theme.muted);
        return 0U;
    }
    const std::string_view all{text_};
    scroll_ = std::min(scroll_, cursor_);
    while ((scroll_ > 0U) && is_continuation(text_[scroll_])) {
        --scroll_;
    }
    // Scroll right until the cursor cell fits; each pass moves one code point.
    while ((scroll_ < cursor_) && (term::text_width(all.substr(scroll_, cursor_ - scroll_)) >= width)) {
        scroll_ = next_boundary(text_, scroll_);
    }
    // Scroll back while the whole tail (and the cursor cell) fits.
    while (scroll_ > 0U) {
        const std::size_t before{prev_boundary(text_, scroll_)};
        if ((term::text_width(all.substr(before)) + 1U) > width) {
            break;
        }
        scroll_ = before;
    }
    canvas.text(0U, 0U, all.substr(scroll_), theme.text);
    const std::size_t x{term::text_width(all.substr(scroll_, cursor_ - scroll_))};
    return static_cast<std::uint16_t>(std::min(x, width - 1U));
}

}  // namespace bord::ui
