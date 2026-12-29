#include "test_framework.hpp"

// Tests of bord/ui/theme.hpp.

#include <array>
#include <string_view>

#include "bord/ui/theme.hpp"

TEST_CASE(theme_every_builtin_found_by_name) {
    const auto themes{bord::ui::builtin_themes()};
    CHECK(themes.size() == 4U);
    for (const bord::ui::Theme& t : themes) {
        const bord::ui::Theme* found{bord::ui::find_theme(t.name)};
        REQUIRE(found != nullptr);
        CHECK(found == &t);
    }
    CHECK(bord::ui::find_theme("classic") != nullptr);
    CHECK(bord::ui::find_theme("neon") != nullptr);
    CHECK(bord::ui::find_theme("amber") != nullptr);
    CHECK(bord::ui::find_theme("mono") != nullptr);
    CHECK(bord::ui::find_theme("nope") == nullptr);
    CHECK(bord::ui::find_theme("") == nullptr);
    CHECK(bord::ui::find_theme("Classic") == nullptr);
}

TEST_CASE(theme_default_is_classic) {
    CHECK(bord::ui::default_theme().name == std::string_view{"classic"});
    CHECK(&bord::ui::default_theme() == bord::ui::find_theme("classic"));
    CHECK(bord::ui::default_theme().box == bord::ui::BoxStyle::kRounded);
    CHECK(bord::ui::default_theme().accent.fg == bord::term::Color::indexed(14U));
}

TEST_CASE(theme_mono_has_only_default_colours) {
    const bord::ui::Theme* mono{bord::ui::find_theme("mono")};
    REQUIRE(mono != nullptr);
    const std::array<const bord::term::Style*, 13> styles{
        &mono->base,   &mono->panel,     &mono->border, &mono->border_focus, &mono->title, &mono->text, &mono->muted,
        &mono->accent, &mono->selection, &mono->good,   &mono->warn,         &mono->bad,   &mono->hud};
    for (const bord::term::Style* s : styles) {
        CHECK(s->fg == bord::term::Color{});
        CHECK(s->bg == bord::term::Color{});
    }
    CHECK(mono->box == bord::ui::BoxStyle::kAscii);
    CHECK((mono->title.attrs & bord::term::attr::kBold) != 0U);
    CHECK((mono->muted.attrs & bord::term::attr::kDim) != 0U);
    CHECK((mono->selection.attrs & bord::term::attr::kReverse) != 0U);
    CHECK((mono->bad.attrs & bord::term::attr::kUnderline) != 0U);
}

TEST_CASE(theme_presets_use_their_palettes) {
    const bord::ui::Theme* neon{bord::ui::find_theme("neon")};
    const bord::ui::Theme* amber{bord::ui::find_theme("amber")};
    REQUIRE(neon != nullptr);
    REQUIRE(amber != nullptr);
    CHECK(neon->box == bord::ui::BoxStyle::kHeavy);
    CHECK(neon->accent.fg.kind == bord::term::Color::Kind::kRgb);
    CHECK(amber->box == bord::ui::BoxStyle::kSingle);
    CHECK(amber->text.fg == bord::term::Color::rgb(255U, 176U, 0U));
    CHECK(amber->muted.fg == bord::term::Color::rgb(160U, 110U, 0U));
    CHECK((amber->selection.attrs & bord::term::attr::kReverse) != 0U);
}
