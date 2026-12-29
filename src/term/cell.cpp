#include "bord/term/cell.hpp"

#include <array>
#include <cstddef>
#include <string_view>

namespace bord::term {

namespace {

struct Rgb final {
    std::int32_t r;
    std::int32_t g;
    std::int32_t b;
};

constexpr std::array<Rgb, 16> kAnsi{{
    {0x00, 0x00, 0x00},
    {0xCD, 0x00, 0x00},
    {0x00, 0xCD, 0x00},
    {0xCD, 0xCD, 0x00},
    {0x00, 0x00, 0xEE},
    {0xCD, 0x00, 0xCD},
    {0x00, 0xCD, 0xCD},
    {0xE5, 0xE5, 0xE5},
    {0x7F, 0x7F, 0x7F},
    {0xFF, 0x00, 0x00},
    {0x00, 0xFF, 0x00},
    {0xFF, 0xFF, 0x00},
    {0x5C, 0x5C, 0xFF},
    {0xFF, 0x00, 0xFF},
    {0x00, 0xFF, 0xFF},
    {0xFF, 0xFF, 0xFF},
}};

constexpr std::array<std::int32_t, 6> kCubeLevels{0, 95, 135, 175, 215, 255};

std::int32_t distance(const Rgb& a, const Rgb& b) noexcept {
    const std::int32_t dr{a.r - b.r};
    const std::int32_t dg{a.g - b.g};
    const std::int32_t db{a.b - b.b};
    return (dr * dr) + (dg * dg) + (db * db);
}

Rgb index_to_rgb(const std::uint8_t index) noexcept {
    if (index < 16U) {
        return kAnsi[index];
    }
    if (index >= 232U) {
        const std::int32_t v{8 + (10 * (static_cast<std::int32_t>(index) - 232))};
        return Rgb{v, v, v};
    }
    const std::int32_t c{static_cast<std::int32_t>(index) - 16};
    return Rgb{kCubeLevels[static_cast<std::size_t>(c / 36)], kCubeLevels[static_cast<std::size_t>((c / 6) % 6)],
               kCubeLevels[static_cast<std::size_t>(c % 6)]};
}

std::size_t nearest_level(const std::int32_t value) noexcept {
    std::size_t best{0U};
    std::int32_t best_diff{1000};
    for (std::size_t i{0U}; i < kCubeLevels.size(); ++i) {
        const std::int32_t diff{(value > kCubeLevels[i]) ? (value - kCubeLevels[i]) : (kCubeLevels[i] - value)};
        if (diff < best_diff) {
            best_diff = diff;
            best = i;
        }
    }
    return best;
}

std::uint8_t rgb_to_256(const Rgb& color) noexcept {
    const std::size_t ri{nearest_level(color.r)};
    const std::size_t gi{nearest_level(color.g)};
    const std::size_t bi{nearest_level(color.b)};
    const Rgb cube{kCubeLevels[ri], kCubeLevels[gi], kCubeLevels[bi]};
    std::uint8_t best{static_cast<std::uint8_t>(16U + (36U * ri) + (6U * gi) + bi)};
    std::int32_t best_dist{distance(color, cube)};
    for (std::uint8_t i{232U}; i != 0U; ++i) {  // 232..255, then wraps to 0.
        const std::int32_t v{8 + (10 * (static_cast<std::int32_t>(i) - 232))};
        const std::int32_t d{distance(color, Rgb{v, v, v})};
        if (d < best_dist) {
            best_dist = d;
            best = i;
        }
    }
    return best;
}

std::uint8_t rgb_to_16(const Rgb& color) noexcept {
    std::uint8_t best{0U};
    std::int32_t best_dist{distance(color, kAnsi[0])};
    for (std::uint8_t i{1U}; i < 16U; ++i) {
        const std::int32_t d{distance(color, kAnsi[i])};
        if (d < best_dist) {
            best_dist = d;
            best = i;
        }
    }
    return best;
}

bool contains(const std::string_view haystack, const std::string_view needle) noexcept {
    return haystack.find(needle) != std::string_view::npos;
}

}  // namespace

ColorDepth detect_color_depth(const char* const term, const char* const colorterm, const char* const no_color) noexcept {
    if ((no_color != nullptr) && (no_color[0] != '\0')) {
        return ColorDepth::kMono;
    }
    if ((term == nullptr) || (term[0] == '\0')) {
        return ColorDepth::kMono;
    }
    const std::string_view term_view{term};
    if (term_view == "dumb") {
        return ColorDepth::kMono;
    }
    if (colorterm != nullptr) {
        const std::string_view ct{colorterm};
        if ((ct == "truecolor") || (ct == "24bit")) {
            return ColorDepth::kTrueColor;
        }
    }
    if (contains(term_view, "256color")) {
        return ColorDepth::kIndexed256;
    }
    if (contains(term_view, "truecolor") || contains(term_view, "direct")) {
        return ColorDepth::kTrueColor;
    }
    return ColorDepth::kAnsi16;
}

Color downgrade(const Color color, const ColorDepth depth) noexcept {
    if (depth == ColorDepth::kMono) {
        return Color::default_color();
    }
    if ((depth == ColorDepth::kTrueColor) || (color.kind == Color::Kind::kDefault)) {
        return color;
    }
    if (depth == ColorDepth::kIndexed256) {
        if (color.kind == Color::Kind::kRgb) {
            return Color::indexed(rgb_to_256(Rgb{color.r, color.g, color.b}));
        }
        return color;
    }
    // kAnsi16.
    if (color.kind == Color::Kind::kRgb) {
        return Color::indexed(rgb_to_16(Rgb{color.r, color.g, color.b}));
    }
    if (color.index < 16U) {
        return color;
    }
    return Color::indexed(rgb_to_16(index_to_rgb(color.index)));
}

}  // namespace bord::term
