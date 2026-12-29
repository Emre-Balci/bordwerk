/// @file about.hpp
/// @brief Version and banner of bordwerk.

#ifndef BORD_APP_ABOUT_HPP
#define BORD_APP_ABOUT_HPP

#include <string>
#include <string_view>

#include "takt/core/status.hpp"

namespace bord::app {

/// @return the version of bordwerk, e.g. "0.1.0".
[[nodiscard]] std::string_view version() noexcept;

/// Renders @p text (one or more lines separated by '\n') in large letters with a built-in 5 x 7 font.
/// @param[out] out the banner, one line per row, each ended by '\n', without trailing blanks; empty on error.
/// @return kOk; kInvalidArgument for empty text or text the font cannot draw; kResourceLimit if it is too large.
[[nodiscard]] takt::Status banner(std::string_view text, std::string& out) noexcept;

}  // namespace bord::app

#endif  // BORD_APP_ABOUT_HPP
