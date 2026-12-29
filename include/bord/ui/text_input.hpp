/// @file text_input.hpp
/// @brief A one-line text field with a cursor.

#ifndef BORD_UI_TEXT_INPUT_HPP
#define BORD_UI_TEXT_INPUT_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "bord/term/event.hpp"
#include "bord/ui/canvas.hpp"
#include "bord/ui/theme.hpp"

namespace bord::ui {

enum class InputResult : std::uint8_t { kIgnored, kHandled, kChanged, kSubmitted, kCancelled };

class TextInput final {
public:
    TextInput() noexcept = default;

    /// Replaces the text (cut at max_bytes() on a code point boundary) and puts the cursor at its end.
    void set_text(std::string_view text) noexcept;
    [[nodiscard]] const std::string& text() const noexcept { return text_; }
    /// The cursor as a byte offset into text(), always on a code point boundary.
    [[nodiscard]] std::size_t cursor() const noexcept { return cursor_; }
    void set_max_bytes(std::size_t max) noexcept { max_bytes_ = max; }
    [[nodiscard]] std::size_t max_bytes() const noexcept { return max_bytes_; }

    /// Printable characters insert (control characters are ignored); paste inserts its text without line breaks;
    /// Left/Right, Home/End (Ctrl+A/Ctrl+E), Backspace, Delete, Ctrl+U (delete to start), Ctrl+K (to end),
    /// Ctrl+W (previous word); Enter → kSubmitted; Escape → kCancelled.
    InputResult handle(const term::Event& event) noexcept;

    /// Draws the text on row 0 of @p canvas in theme.text (theme.muted @p placeholder when empty), scrolled so that
    /// the cursor is visible. @return the cursor's x in the canvas, for Screen::set_cursor (when focused).
    std::uint16_t draw(Canvas& canvas, const Theme& theme, std::string_view placeholder = {}) noexcept;

private:
    std::string text_{};
    std::size_t cursor_{0U};
    std::size_t max_bytes_{4096U};
    std::size_t scroll_{0U};  ///< the first visible byte
};

}  // namespace bord::ui

#endif  // BORD_UI_TEXT_INPUT_HPP
