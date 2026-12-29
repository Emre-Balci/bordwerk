/// @file layout.hpp
/// @brief Splitting a rectangle into rows or columns.

#ifndef BORD_UI_LAYOUT_HPP
#define BORD_UI_LAYOUT_HPP

#include <cstdint>

#include "bord/ui/canvas.hpp"
#include "takt/containers/span.hpp"

namespace bord::ui {

/// How much of the split length one part takes.
struct Constraint final {
    enum class Kind : std::uint8_t { kFixed, kPercent, kFlex };
    Kind kind{Kind::kFlex};
    std::uint16_t value{1U};  ///< cells (kFixed), percent 0-100 (kPercent), weight >= 1 (kFlex)

    [[nodiscard]] static constexpr Constraint fixed(const std::uint16_t cells) noexcept {
        return Constraint{Kind::kFixed, cells};
    }
    [[nodiscard]] static constexpr Constraint percent(const std::uint16_t pct) noexcept {
        return Constraint{Kind::kPercent, pct};
    }
    [[nodiscard]] static constexpr Constraint flex(const std::uint16_t weight = 1U) noexcept {
        return Constraint{Kind::kFlex, weight};
    }
};

/// Splits @p area top to bottom into @p out.size() parts, with @p gap blank rows between parts.
/// Rules: the gaps come off first; then kFixed and kPercent parts (percent of what is left after the gaps, rounded
/// down) are given their size in order, each clamped to what remains; kFlex parts share the rest by weight, rounded
/// down, the remainder going to the last kFlex part. With no kFlex part, unused rows stay unused at the bottom.
/// Parts that get no room are empty rectangles at the end of the area. @p constraints and @p out have the same size
/// (TAKT_ASSERT); width and x of every part are @p area's.
void split_rows(const Rect& area, takt::Span<const Constraint> constraints, takt::Span<Rect> out,
                std::uint16_t gap = 0U) noexcept;

/// The same, left to right into columns.
void split_columns(const Rect& area, takt::Span<const Constraint> constraints, takt::Span<Rect> out,
                   std::uint16_t gap = 0U) noexcept;

/// A @p width x @p height rectangle centred in @p outer (clamped to it).
[[nodiscard]] Rect centered(const Rect& outer, std::uint16_t width, std::uint16_t height) noexcept;

}  // namespace bord::ui

#endif  // BORD_UI_LAYOUT_HPP
