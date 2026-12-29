/// @file theme.hpp
/// @brief Named sets of styles, so scenes never hard-code colours.

#ifndef BORD_UI_THEME_HPP
#define BORD_UI_THEME_HPP

#include <string_view>

#include "takt/containers/span.hpp"
#include "bord/term/cell.hpp"
#include "bord/ui/canvas.hpp"

namespace bord::ui {

struct Theme final {
    std::string_view name{};
    term::Style base{};          ///< the screen's background and default text
    term::Style panel{};         ///< inside panels and cards
    term::Style border{};
    term::Style border_focus{};  ///< the border of the focused panel
    term::Style title{};
    term::Style text{};
    term::Style muted{};         ///< secondary text, hints
    term::Style accent{};        ///< highlights, the game's signature colour
    term::Style selection{};     ///< the selected row or card
    term::Style good{};
    term::Style warn{};
    term::Style bad{};
    term::Style hud{};           ///< the top and bottom bars
    BoxStyle box{BoxStyle::kRounded};
};

/// The built-in themes, in this order: "classic" (default; blue and cyan on the terminal's background), "neon"
/// (magenta and green, truecolour-first), "amber" (a monochrome amber CRT), "mono" (attributes only: bold, dim,
/// reverse; for kMono terminals and NO_COLOR). Colours are chosen so that downgrade() to 16 colours stays legible.
[[nodiscard]] takt::Span<const Theme> builtin_themes() noexcept;

/// The built-in theme named @p name, or nullptr.
[[nodiscard]] const Theme* find_theme(std::string_view name) noexcept;

/// The default theme ("classic").
[[nodiscard]] const Theme& default_theme() noexcept;

}  // namespace bord::ui

#endif  // BORD_UI_THEME_HPP
