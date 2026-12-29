/// @file log_view.hpp
/// @brief A view on growing output that follows the end until the user scrolls up, and moves along long lines.

#ifndef BORD_UI_LOG_VIEW_HPP
#define BORD_UI_LOG_VIEW_HPP

#include <cstddef>
#include <string>

#include "bord/term/event.hpp"
#include "bord/ui/canvas.hpp"
#include "bord/ui/theme.hpp"
#include "takt/containers/span.hpp"

namespace bord::ui {

struct LogState final {
    std::size_t offset{0U};  ///< the first visible line when not following
    bool follow{true};       ///< show the last lines; scrolling up turns it off, End or scrolling to the end on
    std::size_t column{0U};  ///< cells of the lines that are left of the view
    std::size_t beyond{0U};  ///< cells of the longest line in the view that are right of it, at the last draw

    /// Whether Left and Right have something to move: a line in the view is longer than it, or the view was moved.
    [[nodiscard]] bool cuts_lines() const noexcept {
        return (column > 0U) || (beyond > 0U);
    }
};

/// Up/Down, PageUp/PageDown, Home/End and the wheel move through the lines; Left and Right move along lines that are
/// longer than the view, at most to the end of the longest one in it; Home and End go back to their start too.
/// @return true when the event was used.
bool log_navigate(LogState& state, const term::Event& event, std::size_t count, std::uint16_t page) noexcept;

/// Draws @p lines (not wrapped; cut with slice_text) in theme.text, the last ones when following. Lines starting
/// with "error" or "warning" (case-insensitive, after an optional "[...] " prefix) use theme.bad and theme.warn.
/// A "↓ more" marker is drawn in the bottom-right corner when not following and lines are below the view.
/// Notes state.beyond.
void draw_log(Canvas& canvas, LogState& state, takt::Span<const std::string> lines, const Theme& theme) noexcept;

}  // namespace bord::ui

#endif  // BORD_UI_LOG_VIEW_HPP
