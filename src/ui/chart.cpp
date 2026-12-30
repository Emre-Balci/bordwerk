#include "bord/ui/chart.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string>

#include "takt/numeric/float.hpp"
#include "takt/numeric/integer.hpp"
#include "bord/term/utf8.hpp"
#include "bord/ui/text.hpp"

namespace bord::ui {

namespace {

constexpr std::array<char32_t, 8U> kHorizontal{U'▏', U'▎', U'▍', U'▌',
                                               U'▋', U'▊', U'▉', U'█'};
constexpr std::array<char32_t, 8U> kVertical{U'▁', U'▂', U'▃', U'▄',
                                             U'▅', U'▆', U'▇', U'█'};

/// @p ratio clamped to [0, 1]; NaN gives 0.
float clamp01(const float ratio) noexcept {
    float result{0.0F};
    if (std::isnan(ratio) || (ratio <= 0.0F)) {
        result = 0.0F;
    } else if (ratio >= 1.0F) {
        result = 1.0F;
    } else {
        result = ratio;
    }
    return result;
}

/// Eighths of a cell: @p ratio of @p cells cells.
std::uint32_t eighths_of(const float ratio, const std::uint32_t cells) noexcept {
    const float total{clamp01(ratio) * static_cast<float>(cells * 8U)};
    const std::uint32_t eighths{takt::saturating_round<std::uint32_t>(total)};
    return std::min(eighths, cells * 8U);
}

/// A gauge's bar: @p full cells, then one that is filled for @p part eighths.
struct Bar final {
    std::uint32_t full{0U};
    std::uint32_t part{0U};
    term::Style fill{};
    term::Style partial{};
    term::Style empty{};
};

/// The style of the label's character in column @p x.
term::Style label_style(const Bar& bar, const std::uint32_t x) noexcept {
    term::Style style{bar.empty};
    if (x < bar.full) {
        style = bar.fill;
        style.attrs = static_cast<std::uint8_t>(style.attrs | term::attr::kReverse);
    } else if ((x == bar.full) && (bar.part > 0U)) {
        style = bar.partial;
    } else {
        // Beyond the bar: the empty style.
    }
    return style;
}

/// Writes @p label in the middle of the row, over the bar.
void draw_gauge_label(Canvas& canvas, const std::uint16_t y, const std::string_view label, const Bar& bar) noexcept {
    const std::uint16_t width{canvas.width()};
    const std::string fitted{fit_text(label, width)};
    const std::size_t label_width{term::text_width(fitted)};
    std::uint32_t x{takt::saturating_narrow<std::uint32_t>((width - std::min<std::size_t>(label_width, width)) / 2U)};
    const std::uint32_t start{x};
    std::uint16_t last{0U};  // the character that a mark belongs to
    std::size_t pos{0U};
    // Each pass consumes at least one byte of the label.
    while (pos < fitted.size()) {
        const term::Utf8Step step{term::decode_utf8(std::string_view{fitted}.substr(pos))};
        if (step.length == 0U) {
            break;
        }
        pos += step.length;
        if (term::codepoint_width(step.ch) == 0U) {
            if ((x > start) && term::is_mark(step.ch)) {
                canvas.add_mark(last, y, step.ch);
            }
            continue;
        }
        if (x >= width) {
            break;
        }
        last = static_cast<std::uint16_t>(x);
        const std::uint8_t taken{canvas.put(last, y, step.ch, label_style(bar, x))};
        x += (taken == 0U) ? 1U : taken;
    }
}

}  // namespace

void draw_gauge(Canvas& canvas, const std::uint16_t y, const float ratio, const std::string_view label,
                const term::Style& fill, const term::Style& empty) noexcept {
    const std::uint16_t width{canvas.width()};
    if ((width == 0U) || (y >= canvas.height())) {
        return;
    }
    const std::uint32_t eighths{eighths_of(ratio, width)};
    const std::uint32_t full{eighths / 8U};
    const std::uint32_t part{eighths % 8U};
    term::Style partial{fill};
    partial.bg = empty.bg;
    for (std::uint32_t x{0U}; x < width; ++x) {
        const std::uint16_t cx{static_cast<std::uint16_t>(x)};
        if (x < full) {
            static_cast<void>(canvas.put(cx, y, kHorizontal[7U], fill));  // what is outside is cut off
        } else if ((x == full) && (part > 0U)) {
            static_cast<void>(canvas.put(cx, y, kHorizontal[part - 1U], partial));  // what is outside is cut off
        } else {
            static_cast<void>(canvas.put(cx, y, U' ', empty));  // what is outside is cut off
        }
    }
    if (label.empty()) {
        return;
    }
    draw_gauge_label(canvas, y, label, Bar{full, part, fill, partial, empty});
}

void draw_sparkline(Canvas& canvas, const std::uint16_t y, const takt::Span<const float> values, const float min,
                    const float max, const term::Style& style) noexcept {
    const std::size_t width{canvas.width()};
    if ((width == 0U) || (y >= canvas.height()) || values.empty()) {
        return;
    }
    const std::size_t shown{std::min(values.size(), width)};
    const std::size_t first{values.size() - shown};
    float lo{min};
    float hi{max};
    if (!(max > min)) {
        lo = 0.0F;
        hi = 0.0F;
        bool any{false};
        for (std::size_t i{0U}; i < shown; ++i) {
            const float v{values[first + i]};
            if (!std::isfinite(v)) {
                continue;
            }
            if (!any) {
                lo = v;
                hi = v;
                any = true;
            } else {
                lo = std::min(lo, v);
                hi = std::max(hi, v);
            }
        }
    }
    const float span{hi - lo};
    const std::size_t offset{width - shown};
    for (std::size_t i{0U}; i < shown; ++i) {
        const float v{values[first + i]};
        const std::uint16_t cx{static_cast<std::uint16_t>(offset + i)};
        if (std::isnan(v)) {
            static_cast<void>(canvas.put(cx, y, U' ', style));  // what is outside is cut off
            continue;
        }
        std::uint32_t level{0U};
        if (span > 0.0F) {
            level = takt::saturating_round<std::uint32_t>(clamp01((v - lo) / span) * 7.0F);
        }
        // Ignored: what is outside is cut off.
        static_cast<void>(canvas.put(cx, y, kVertical[std::min<std::uint32_t>(level, 7U)], style));
    }
}

namespace {

/// One bar of @p bar_width cells at column @p x0, @p eighths high, rising from row @p rows - 1.
void draw_column(Canvas& canvas, const std::uint32_t x0, const std::uint16_t bar_width, const std::uint32_t rows,
                 const std::uint32_t eighths, const term::Style& bar) noexcept {
    const std::uint32_t full{eighths / 8U};
    const std::uint32_t part{eighths % 8U};
    const std::uint32_t cells{full + ((part > 0U) ? 1U : 0U)};
    for (std::uint32_t k{0U}; k < cells; ++k) {
        const char32_t glyph{(k < full) ? kVertical[7U] : kVertical[part - 1U]};
        const std::uint16_t cy{static_cast<std::uint16_t>(rows - 1U - k)};
        for (std::uint32_t dx{0U}; dx < bar_width; ++dx) {
            // Ignored: what is outside is cut off.
            static_cast<void>(canvas.put(static_cast<std::uint16_t>(x0 + dx), cy, glyph, bar));
        }
    }
}

/// The first glyphs of @p text that fit in @p bar_width cells, at column @p x0 of row @p y.
void draw_label(Canvas& canvas, const std::uint32_t x0, const std::uint16_t y, const std::uint16_t bar_width,
                const std::string_view text, const term::Style& style) noexcept {
    std::uint32_t used{0U};
    std::uint16_t last{0U};  // the character that a mark belongs to
    std::size_t pos{0U};
    // Each pass consumes at least one byte of the label.
    while (pos < text.size()) {
        const term::Utf8Step step{term::decode_utf8(text.substr(pos))};
        if (step.length == 0U) {
            break;
        }
        pos += step.length;
        const std::uint8_t w{term::codepoint_width(step.ch)};
        if ((used + w) > bar_width) {
            break;
        }
        if (w > 0U) {
            last = static_cast<std::uint16_t>(x0 + used);
            static_cast<void>(canvas.put(last, y, step.ch, style));  // what is outside is cut off
            used += w;
        } else if ((used > 0U) && term::is_mark(step.ch)) {
            canvas.add_mark(last, y, step.ch);
        } else {
            // Nothing to draw.
        }
    }
}

}  // namespace

void draw_bars(Canvas& canvas, const takt::Span<const float> values,
               const takt::Span<const std::string_view> labels, const float max, const std::uint16_t bar_width,
               const term::Style& bar, const term::Style& label) noexcept {
    const std::uint16_t width{canvas.width()};
    const std::uint16_t height{canvas.height()};
    if ((width == 0U) || (height == 0U) || (bar_width == 0U) || values.empty()) {
        return;
    }
    const bool has_labels{!labels.empty()};
    const std::uint32_t rows{has_labels ? (height - 1U) : height};
    float top{max};
    if (!(top > 0.0F)) {
        top = 0.0F;
        for (std::size_t i{0U}; i < values.size(); ++i) {
            if (std::isfinite(values[i])) {
                top = std::max(top, values[i]);
            }
        }
    }
    const std::uint32_t pitch{static_cast<std::uint32_t>(bar_width) + 1U};
    for (std::size_t i{0U}; i < values.size(); ++i) {
        const std::uint32_t x0{static_cast<std::uint32_t>(i) * pitch};
        if (x0 >= width) {
            break;
        }
        const float ratio{(top > 0.0F) ? (values[i] / top) : 0.0F};
        draw_column(canvas, x0, bar_width, rows, eighths_of(ratio, rows), bar);
        if (has_labels && (i < labels.size())) {
            draw_label(canvas, x0, static_cast<std::uint16_t>(height - 1U), bar_width, labels[i], label);
        }
    }
}

}  // namespace bord::ui
