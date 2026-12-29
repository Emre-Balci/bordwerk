/// @file text.hpp
/// @brief Wrapping and drawing paragraphs.

#ifndef BORD_UI_TEXT_HPP
#define BORD_UI_TEXT_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "bord/term/cell.hpp"
#include "bord/ui/canvas.hpp"

namespace bord::ui {

/// Wraps UTF-8 @p text to lines at most @p width cells wide (display width, term::text_width), appending them to
/// @p lines. '\n' ends a line; lines break at spaces, and a word wider than @p width is cut at a code point
/// boundary. Spaces at the break are dropped. @p width 0 appends nothing. At most @p max_lines lines are appended.
void wrap_text(std::string_view text, std::uint16_t width, std::vector<std::string>& lines,
               std::size_t max_lines = 10000U) noexcept;

/// The longest prefix of @p text that is at most @p width cells wide, ending with "…" when it was cut.
[[nodiscard]] std::string fit_text(std::string_view text, std::uint16_t width) noexcept;

/// The longest end of @p text that is at most @p width cells wide, starting with "…" when it was cut: for a path, whose
/// end says which file it is.
[[nodiscard]] std::string fit_text_end(std::string_view text, std::uint16_t width) noexcept;

/// The cells [@p column, @p column + @p width) of @p text: what a view of @p width cells shows of a long line it has
/// been moved along. "…" stands in the first cell when text is left out before the view, and at the end when text is
/// left out after it. Column 0 gives fit_text().
[[nodiscard]] std::string slice_text(std::string_view text, std::size_t column, std::uint16_t width) noexcept;

/// Draws @p text wrapped to the canvas's width, from row @p first_line of the wrapped lines (scrolling).
/// @return the number of wrapped lines in total (for scroll bars).
std::size_t draw_paragraph(Canvas& canvas, std::string_view text, const term::Style& style, Align align = Align::kLeft,
                           std::size_t first_line = 0U) noexcept;

}  // namespace bord::ui

#endif  // BORD_UI_TEXT_HPP
