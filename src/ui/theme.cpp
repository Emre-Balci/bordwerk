#include "bord/ui/theme.hpp"

#include <array>
#include <cstddef>

namespace bord::ui {

namespace {

using term::Color;
using term::Style;
using term::attr::kBold;
using term::attr::kDim;
using term::attr::kNone;
using term::attr::kReverse;
using term::attr::kUnderline;

constexpr Style style(const Color fg, const Color bg = Color{}, const std::uint8_t attrs = kNone) noexcept {
    return Style{fg, bg, attrs};
}
constexpr Color idx(const std::uint8_t i) noexcept {
    return Color::indexed(i);
}
constexpr Color rgb(const std::uint8_t r, const std::uint8_t g, const std::uint8_t b) noexcept {
    return Color::rgb(r, g, b);
}

constexpr std::array<Theme, 4> kThemes{{
    // classic
    Theme{"classic", Style{}, Style{}, style(idx(8U)), style(idx(12U)), style(idx(15U), Color{}, kBold), Style{},
          style(idx(8U)), style(idx(14U)), style(idx(15U), idx(4U)), style(idx(10U)), style(idx(11U)), style(idx(9U)),
          style(idx(15U), idx(4U)), BoxStyle::kRounded},
    // neon
    Theme{"neon", Style{}, Style{}, style(rgb(140U, 0U, 200U)), style(rgb(0U, 255U, 128U)),
          style(rgb(0U, 255U, 255U), Color{}, kBold), Style{}, style(rgb(130U, 130U, 170U)), style(rgb(255U, 0U, 200U)),
          style(rgb(0U, 0U, 0U), rgb(255U, 0U, 200U)), style(rgb(0U, 255U, 128U)), style(rgb(255U, 230U, 0U)),
          style(rgb(255U, 50U, 90U)), style(rgb(0U, 255U, 255U), rgb(40U, 0U, 70U)), BoxStyle::kHeavy},
    // amber
    Theme{"amber", style(rgb(255U, 176U, 0U)), style(rgb(255U, 176U, 0U)), style(rgb(160U, 110U, 0U)),
          style(rgb(255U, 176U, 0U), Color{}, kBold), style(rgb(255U, 176U, 0U), Color{}, kBold),
          style(rgb(255U, 176U, 0U)), style(rgb(160U, 110U, 0U)), style(rgb(255U, 200U, 60U)),
          style(rgb(255U, 176U, 0U), Color{}, kReverse), style(rgb(255U, 200U, 60U)), style(rgb(255U, 150U, 0U)),
          style(rgb(255U, 110U, 0U), Color{}, kBold), style(rgb(255U, 176U, 0U), Color{}, kReverse), BoxStyle::kSingle},
    // mono
    Theme{"mono", Style{}, Style{}, Style{}, style(Color{}, Color{}, kBold), style(Color{}, Color{}, kBold), Style{},
          style(Color{}, Color{}, kDim), style(Color{}, Color{}, kBold), style(Color{}, Color{}, kReverse), Style{},
          style(Color{}, Color{}, kBold), style(Color{}, Color{}, static_cast<std::uint8_t>(kBold | kUnderline)),
          style(Color{}, Color{}, kReverse), BoxStyle::kAscii},
}};

}  // namespace

takt::Span<const Theme> builtin_themes() noexcept {
    return takt::Span<const Theme>{kThemes.data(), kThemes.size()};
}

const Theme* find_theme(const std::string_view name) noexcept {
    const Theme* found{nullptr};
    for (std::size_t i{0U}; i < kThemes.size(); ++i) {
        if (kThemes[i].name == name) {
            found = &kThemes[i];
            break;
        }
    }
    return found;
}

const Theme& default_theme() noexcept {
    return kThemes[0];
}

}  // namespace bord::ui
