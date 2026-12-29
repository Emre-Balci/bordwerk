#include "bord/ui/layout.hpp"

#include <algorithm>
#include <cstddef>

#include "takt/core/assert.hpp"

namespace bord::ui {

namespace {

/// Fills the length field (width) of every @p out part with its size: fixed and percent first, then flex.
void size_parts(const takt::Span<const Constraint> constraints, const takt::Span<Rect> out, const std::size_t n,
                const std::uint64_t avail) noexcept {
    std::uint64_t remaining{avail};
    std::uint64_t weight_sum{0U};
    std::size_t last_flex{n};
    for (std::size_t i{0U}; i < n; ++i) {
        const Constraint& c{constraints[i]};
        std::uint64_t size{0U};
        if (c.kind == Constraint::Kind::kFlex) {
            weight_sum += std::max<std::uint16_t>(c.value, 1U);
            last_flex = i;
        } else {
            size = (c.kind == Constraint::Kind::kFixed) ? std::uint64_t{c.value}
                                                        : ((avail * std::min<std::uint16_t>(c.value, 100U)) / 100U);
            size = std::min(size, remaining);
            remaining -= size;
        }
        out[i] = Rect{0U, 0U, static_cast<std::uint16_t>(size), 0U};
    }
    const std::uint64_t flex_total{remaining};
    std::uint64_t given{0U};
    for (std::size_t i{0U}; i < n; ++i) {
        if (constraints[i].kind == Constraint::Kind::kFlex) {
            const std::uint64_t share{(flex_total * std::max<std::uint16_t>(constraints[i].value, 1U)) / weight_sum};
            const std::uint64_t size{(i == last_flex) ? (flex_total - given) : share};
            given += size;
            out[i] = Rect{0U, 0U, static_cast<std::uint16_t>(size), 0U};
        }
    }
}

void split(const Rect& area, const takt::Span<const Constraint> constraints, const takt::Span<Rect> out,
           const std::uint16_t gap, const bool vertical) noexcept {
    TAKT_ASSERT(constraints.size() == out.size());
    const std::size_t n{std::min(constraints.size(), out.size())};
    const std::uint64_t total{vertical ? area.height : area.width};
    const std::uint64_t gaps{(n > 0U) ? (static_cast<std::uint64_t>(gap) * (n - 1U)) : 0U};
    size_parts(constraints, out, n, (total > gaps) ? (total - gaps) : 0U);

    std::uint64_t pos{0U};
    for (std::size_t i{0U}; i < n; ++i) {
        const std::uint64_t size{out[i].width};
        const std::uint64_t at{(size > 0U) ? pos : total};
        const std::uint16_t length{static_cast<std::uint16_t>(size)};
        if (vertical) {
            out[i] = Rect{area.x, static_cast<std::uint16_t>(area.y + at), area.width, length};
        } else {
            out[i] = Rect{static_cast<std::uint16_t>(area.x + at), area.y, length, area.height};
        }
        pos += (size > 0U) ? (size + gap) : 0U;
    }
}

}  // namespace

void split_rows(const Rect& area, const takt::Span<const Constraint> constraints, const takt::Span<Rect> out,
                const std::uint16_t gap) noexcept {
    split(area, constraints, out, gap, true);
}

void split_columns(const Rect& area, const takt::Span<const Constraint> constraints, const takt::Span<Rect> out,
                   const std::uint16_t gap) noexcept {
    split(area, constraints, out, gap, false);
}

Rect centered(const Rect& outer, const std::uint16_t width, const std::uint16_t height) noexcept {
    const std::uint16_t w{std::min(width, outer.width)};
    const std::uint16_t h{std::min(height, outer.height)};
    return Rect{static_cast<std::uint16_t>(outer.x + ((outer.width - w) / 2U)),
                static_cast<std::uint16_t>(outer.y + ((outer.height - h) / 2U)), w, h};
}

}  // namespace bord::ui
