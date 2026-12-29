/// @file chart.hpp
/// @brief Gauges, sparklines and bar charts for the dashboard.

#ifndef BORD_UI_CHART_HPP
#define BORD_UI_CHART_HPP

#include <string_view>

#include "takt/containers/span.hpp"
#include "bord/term/cell.hpp"
#include "bord/ui/canvas.hpp"

namespace bord::ui {

/// A horizontal bar on row @p y filled to @p ratio (clamped to [0, 1]; NaN counts as 0) of the canvas's width, at
/// eighth-cell precision (▏▎▍▌▋▊▉█) in @p fill, the rest in @p empty. @p label is drawn centred over the bar,
/// each glyph keeping the style of the cell it lands on but with reverse video on the filled part.
void draw_gauge(Canvas& canvas, std::uint16_t y, float ratio, std::string_view label, const term::Style& fill,
                const term::Style& empty) noexcept;

/// A sparkline on row @p y: the last canvas-width @p values, right-aligned, each as one of ▁▂▃▄▅▆▇█ scaled between
/// @p min and @p max (values outside are clamped; when max <= min, the range of the shown values is used; NaN is a
/// blank).
void draw_sparkline(Canvas& canvas, std::uint16_t y, takt::Span<const float> values, float min, float max,
                    const term::Style& style) noexcept;

/// Vertical bars over the whole canvas, one per value, @p bar_width cells wide with one blank between, heights at
/// eighth-cell precision scaled to @p max (when <= 0, the largest value). The bottom row holds @p labels (first
/// glyphs that fit) when not empty.
void draw_bars(Canvas& canvas, takt::Span<const float> values, takt::Span<const std::string_view> labels,
               float max, std::uint16_t bar_width, const term::Style& bar, const term::Style& label) noexcept;

}  // namespace bord::ui

#endif  // BORD_UI_CHART_HPP
