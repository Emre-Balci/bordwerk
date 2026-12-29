#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "takt/numeric/float.hpp"
#include "takt/time/clock.hpp"
#include "bord/app/app.hpp"
#include "bord/app/scene.hpp"
#include "bord/app/scenes.hpp"
#include "bord/term/event.hpp"
#include "bord/ui/animation.hpp"
#include "bord/ui/canvas.hpp"
#include "bord/ui/sprite.hpp"

namespace bord::app {

namespace {

using namespace std::chrono_literals;

constexpr std::uint32_t kStarSeed{0x2545F491U};
constexpr std::uint16_t kCellsPerStar{40U};
constexpr std::uint16_t kGlintWidth{5U};
constexpr float kGlintSweep{0.6F};  ///< the part of the period in which the band moves; the rest it rests

class TitleScene final : public Scene {
public:
    TitleScene() noexcept = default;

    [[nodiscard]] std::string_view title() const noexcept override { return "Title"; }
    [[nodiscard]] bool hides_log_panel() const noexcept override { return true; }

    bool on_event(App& app, const term::Event& event) noexcept override {
        const bool key{event.type == term::EventType::kKey};
        const bool press{(event.type == term::EventType::kMouse) && (event.mouse_action == term::MouseAction::kPress)};
        if (!key && !press) {
            return false;
        }
        if (key && (event.key == term::Key::kChar) && ((event.mods & term::mod::kCtrl) != 0U) &&
            (event.ch == U'c')) {
            return false;  // Ctrl+C still quits
        }
        app.replace(make_hub_scene(), Transition::kDissolve);
        return true;
    }

    void update(App& app, const takt::Duration dt) noexcept override {
        if (app.animate()) {
            clock_.update(dt);
            app.keep_animating(200ms);
        }
    }

    void draw(App& app, ui::Canvas& canvas) noexcept override {
        const ui::Theme& theme{app.theme()};
        const std::uint16_t width{canvas.width()};
        const std::uint16_t height{canvas.height()};
        if ((width == 0U) || (height == 0U)) {
            return;
        }
        const bool moving{app.animate()};
        const bool reduced{app.settings().animations == Animations::kReduced};
        draw_stars(canvas, theme, moving, reduced);

        build_banner(app, width, theme);
        const std::uint16_t art_height{has_banner_ ? banner_.height() : std::uint16_t{1U}};
        const std::uint16_t block{static_cast<std::uint16_t>(art_height + 2U)};
        const std::uint16_t top{static_cast<std::uint16_t>((height > block) ? ((height - block) / 3U) : 0U)};
        if (has_banner_) {
            const auto x{static_cast<std::uint16_t>((width - banner_.width()) / 2U)};
            // No stars inside the letters' box: they read as stray pixels of the banner.
            canvas.fill_rect(ui::Rect{x, top, banner_.width(), banner_.height()}, theme.base);
            banner_.draw(canvas, x, top, 0U);
            if (moving) {
                draw_glint(canvas, theme, x, top);
            }
        } else {
            term::Style bold{theme.title};
            bold.attrs = static_cast<std::uint8_t>(bold.attrs | term::attr::kBold);
            canvas.text_aligned(top, app.registry().app_name(), bold, ui::Align::kCenter);
        }
        const auto tagline_y{static_cast<std::uint16_t>(top + art_height + 1U)};
        canvas.text_aligned(tagline_y, app.registry().tagline(), theme.muted, ui::Align::kCenter);

        const bool shown{!moving || (clock_.phase(1s) < 0.5F)};
        const auto prompt_y{static_cast<std::uint16_t>(
            std::min<std::uint16_t>(static_cast<std::uint16_t>(height - 1U),
                                    std::max<std::uint16_t>(static_cast<std::uint16_t>(tagline_y + 2U),
                                                            static_cast<std::uint16_t>((height * 2U) / 3U))))};
        if (shown) {
            canvas.text_aligned(prompt_y, "Press any key", theme.text, ui::Align::kCenter);
        }
    }

    void key_hints(std::vector<KeyHint>& out) const noexcept override { out.push_back({"Any key", "Start"}); }

private:
    void build_banner(const App& app, const std::uint16_t width, const ui::Theme& theme) noexcept {
        if (built_width_ == width) {
            return;
        }
        built_width_ = width;
        has_banner_ = false;
        term::Style style{theme.title};
        style.attrs = static_cast<std::uint8_t>(style.attrs | term::attr::kBold);
        for (const ui::BannerFont font : {ui::BannerFont::kBlock, ui::BannerFont::kCompact}) {
            ui::Sprite sprite{};
            if ((ui::sprite_from_banner(app.registry().app_name(), font, style, sprite) == takt::Status::kOk) &&
                (sprite.width() <= width) && (sprite.frame_count() > 0U)) {
                banner_ = std::move(sprite);
                has_banner_ = true;
                break;
            }
        }
    }

    /// A diagonal band of the accent colour over the banner's ink, moving left to right every 2.5 s.
    void draw_glint(ui::Canvas& canvas, const ui::Theme& theme, const std::uint16_t x0,
                    const std::uint16_t y0) const noexcept {
        const float phase{clock_.phase(2500ms)};
        if (phase >= kGlintSweep) {
            return;
        }
        const term::CellBuffer* const frame{banner_.frame(0U)};
        if (frame == nullptr) {
            return;
        }
        const std::int32_t rows{static_cast<std::int32_t>(banner_.height())};
        const std::int32_t span{static_cast<std::int32_t>(banner_.width()) + (2 * rows) + kGlintWidth};
        const std::int32_t position{
            takt::saturating_cast<std::int32_t>((phase / kGlintSweep) * static_cast<float>(span)) -
            static_cast<std::int32_t>(kGlintWidth)};
        for (std::int32_t y{0}; y < rows; ++y) {
            for (std::int32_t x{0}; x < static_cast<std::int32_t>(banner_.width()); ++x) {
                const std::int32_t lean{x + (2 * (rows - 1 - y))};
                const std::int32_t d{lean - position};
                const term::Cell* const cell{frame->cell(static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y))};
                if ((d >= 0) && (d < static_cast<std::int32_t>(kGlintWidth)) && (cell != nullptr) &&
                    (cell->ch != U' ') && (cell->width != 0U)) {
                    canvas.restyle(ui::Rect{static_cast<std::uint16_t>(x0 + x), static_cast<std::uint16_t>(y0 + y), 1U, 1U},
                                   theme.accent);
                }
            }
        }
    }

    void draw_stars(ui::Canvas& canvas, const ui::Theme& theme, const bool moving, const bool reduced) const noexcept {
        const std::uint32_t cells{static_cast<std::uint32_t>(canvas.width()) * canvas.height()};
        std::uint32_t count{cells / kCellsPerStar};
        if (reduced) {
            count /= 2U;
        }
        const float phase{moving ? clock_.phase(reduced ? 6000ms : 3000ms) : 0.0F};
        std::uint32_t state{kStarSeed};
        for (std::uint32_t i{0U}; i < count; ++i) {
            state = (state * 1664525U) + 1013904223U;
            const auto x{static_cast<std::uint16_t>((state >> 8U) % canvas.width())};
            state = (state * 1664525U) + 1013904223U;
            const auto y{static_cast<std::uint16_t>((state >> 8U) % canvas.height())};
            state = (state * 1664525U) + 1013904223U;
            const float offset{static_cast<float>((state >> 16U) & 0xFFU) / 256.0F};
            float v{phase + offset};
            if (v >= 1.0F) {
                v -= 1.0F;
            }
            const std::int32_t step{takt::saturating_cast<std::int32_t>(v * 3.0F)};
            char32_t glyph{U'*'};
            if (step <= 0) {
                glyph = U'.';
            } else if (step == 1) {
                glyph = U'·';
            } else {
                // Brightest star.
            }
            canvas.put(x, y, glyph, theme.muted);
        }
    }

    ui::FrameClock clock_{};
    ui::Sprite banner_{};
    bool has_banner_{false};
    std::uint16_t built_width_{0U};
};

}  // namespace

std::unique_ptr<Scene> make_title_scene() noexcept { return std::make_unique<TitleScene>(); }

}  // namespace bord::app
