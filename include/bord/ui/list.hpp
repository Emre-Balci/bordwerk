/// @file list.hpp
/// @brief A scrolling, selectable list and the selection state that List, Table and LogView share.

#ifndef BORD_UI_LIST_HPP
#define BORD_UI_LIST_HPP

#include <cstddef>
#include <cstdint>
#include <string>

#include "takt/containers/span.hpp"
#include "bord/term/event.hpp"
#include "bord/ui/canvas.hpp"
#include "bord/ui/theme.hpp"

namespace bord::ui {

/// Which row is selected and which is at the top of the view. Immediate-mode: the caller keeps it between frames.
struct ListState final {
    std::size_t selected{0U};
    std::size_t offset{0U};  ///< the first visible row

    /// Clamps selected to [0, count) (0 when count is 0) and moves offset so that selected is among the @p page
    /// visible rows.
    void clamp(std::size_t count, std::uint16_t page) noexcept;
};

/// Moves the selection for @p event: Up/Down (and k/j), PageUp/PageDown, Home/End (and g/G), mouse wheel (3
/// rows), and a left click on a row of @p view (the list's area in screen coordinates). Clamps the state.
/// @return true when the event was used (the caller should not pass it on).
bool list_navigate(ListState& state, const term::Event& event, std::size_t count, const Rect& view) noexcept;

/// One row of a list.
struct ListItem final {
    std::string text{};
    char32_t icon{0U};           ///< drawn before the text when not 0
    bool marked{false};          ///< a check mark (multi-selection), drawn as '✓' after the icon
    term::Style style{};         ///< used when has_style; otherwise theme.text
    bool has_style{false};
};

/// Draws @p items in the canvas, one per row, from state.offset, the selected row in theme.selection when
/// @p focused (theme.muted-coloured selection otherwise). A scroll bar is drawn in the last column when the items
/// do not fit. Text is cut with fit_text().
void draw_list(Canvas& canvas, const ListState& state, takt::Span<const ListItem> items, const Theme& theme,
               bool focused) noexcept;

}  // namespace bord::ui

#endif  // BORD_UI_LIST_HPP
