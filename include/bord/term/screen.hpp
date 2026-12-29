/// @file screen.hpp
/// @brief Double-buffered screen: draw into back(), render() writes only what changed.

#ifndef BORD_TERM_SCREEN_HPP
#define BORD_TERM_SCREEN_HPP

#include <cstdint>
#include <string>

#include "takt/core/status.hpp"
#include "bord/term/cell.hpp"
#include "bord/term/cell_buffer.hpp"

namespace bord::term {

class Screen final {
public:
    Screen() noexcept = default;

    /// Resizes both buffers (blank) and invalidates the front, so the next render() redraws everything.
    [[nodiscard]] takt::Status resize(std::uint16_t columns, std::uint16_t rows) noexcept;

    /// The buffer to draw the next frame into. It keeps the last frame's content until changed.
    [[nodiscard]] CellBuffer& back() noexcept { return back_; }
    [[nodiscard]] const CellBuffer& back() const noexcept { return back_; }

    /// Where the cursor goes after render(), and whether it is shown (hidden by default).
    void set_cursor(bool visible, std::uint16_t x, std::uint16_t y) noexcept;

    /// The next render() redraws every cell (after a resize, or when the terminal was disturbed: Ctrl+L).
    void invalidate() noexcept { full_redraw_ = true; }

    /// Appends to @p out the escape sequences and text that change what the terminal shows from the last rendered
    /// frame to back(), then remembers back() as shown. Uses absolute cursor moves (CUP), skips unchanged cells,
    /// writes one SGR sequence per style change (colours through downgrade(@p depth)), never writes the last cell
    /// of the last row in a way that scrolls, and resets the style (SGR 0) at the end. Nothing is appended when
    /// nothing changed and the cursor did not move.
    void render(std::string& out, ColorDepth depth) noexcept;

private:
    CellBuffer front_{};
    CellBuffer back_{};
    bool full_redraw_{true};
    bool cursor_visible_{false};
    std::uint16_t cursor_x_{0U};
    std::uint16_t cursor_y_{0U};
    bool cursor_shown_{false};  ///< What the terminal was last told.
};

/// Appends the SGR sequence that selects @p style (from a reset state: "ESC[0;...m") to @p out, with colours
/// downgraded to @p depth. Exposed for tests and for writers of plain styled text.
void append_sgr(const Style& style, ColorDepth depth, std::string& out) noexcept;

}  // namespace bord::term

#endif  // BORD_TERM_SCREEN_HPP
