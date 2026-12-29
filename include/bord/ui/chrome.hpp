/// @file chrome.hpp
/// @brief Frames around content: panels, tabs, dialogs, cards, the HUD bar.

#ifndef BORD_UI_CHROME_HPP
#define BORD_UI_CHROME_HPP

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "takt/containers/span.hpp"
#include "bord/term/event.hpp"
#include "bord/ui/canvas.hpp"
#include "bord/ui/theme.hpp"

namespace bord::ui {

/// A bordered panel with a title, in theme.panel; the border in theme.border_focus when @p focused.
/// @return the canvas inside the border.
Canvas draw_panel(Canvas& canvas, const Rect& r, std::string_view title, const Theme& theme, bool focused) noexcept;

/// Tab titles on row 0, " title " each, the active one in theme.selection, separated by '│'.
/// @return the x of each tab's start in @p starts (as many as fit; the rest are not written).
void draw_tabs(Canvas& canvas, takt::Span<const std::string_view> titles, std::size_t active, const Theme& theme,
               takt::Span<std::uint16_t> starts = {}) noexcept;

/// Lines that may be more than there is room for.
struct ScrollState final {
    std::size_t first{0U};  ///< the first line shown
    std::size_t end{0U};    ///< the largest first; 0: they all fit
    std::size_t page{1U};   ///< how many are shown at once

    /// Before drawing: @p lines lines in @p room rows. Keeps first within what there is.
    void fit(std::size_t lines, std::size_t room) noexcept;
};

/// Up, Down, PageUp, PageDown, Home, End and the wheel. @return whether @p event is one of them and not all lines fit.
bool scroll_navigate(ScrollState& state, const term::Event& event) noexcept;

/// '▲' and '▼' in the last column of @p canvas, on the first and the last of the state.page rows from @p top on, where
/// there are more lines above and below.
void draw_scroll_marks(Canvas& canvas, std::uint16_t top, const ScrollState& state, const Theme& theme) noexcept;

/// The selected button of a dialog, and the lines of its text that are shown.
struct DialogState final {
    std::size_t selected{0U};
    ScrollState text{};
    bool shown{true};  ///< false when the window was too small at the last draw to show the text and the selected button
};

/// Left/Right/Tab move between buttons, Enter chooses, Escape cancels; scroll_navigate()'s keys move a text that is too
/// long for the window. Enter chooses nothing in a window too small to show what it would choose.
/// @return the chosen button's index, @p button_count for cancel, or -1 while undecided (event used or not).
int dialog_navigate(DialogState& state, const term::Event& event, std::size_t button_count) noexcept;

/// A modal box centred in @p canvas: @p title on its border, @p message wrapped inside (at most 60 columns wide),
/// @p buttons on its last row ("[ OK ]", the selected one in theme.selection), whatever the length of the message: when
/// it does not fit, the lines from @p state.text on are shown, with draw_scroll_marks(). When the buttons do not fit
/// beside each other, only the selected one is drawn, between '‹' and '›'. In a window with no room for a line of the
/// text and a button it asks for a larger one instead. Notes the room in @p state.
/// The rest of the canvas is dimmed (restyled with attr::kDim). @return the box's rectangle.
Rect draw_dialog(Canvas& canvas, std::string_view title, std::string_view message,
                 takt::Span<const std::string_view> buttons, DialogState& state, const Theme& theme) noexcept;

/// A hub card: a box with an icon glyph, a title, a one-line subtitle and an optional badge in its top-right
/// corner. @p highlight (0-1, animated by the caller) blends the border from theme.border to theme.accent and,
/// at 1, draws it heavy.
struct CardInfo final {
    std::string_view title{};
    std::string_view subtitle{};
    char32_t icon{0U};
    char32_t badge{0U};
};
void draw_card(Canvas& canvas, const Rect& r, const CardInfo& card, float highlight, const Theme& theme) noexcept;

/// One bar row (theme.hud): @p left left-aligned, @p center centred, @p right right-aligned, each cut if needed.
void draw_bar(Canvas& canvas, std::uint16_t y, std::string_view left, std::string_view center,
              std::string_view right, const Theme& theme) noexcept;

}  // namespace bord::ui

#endif  // BORD_UI_CHROME_HPP
