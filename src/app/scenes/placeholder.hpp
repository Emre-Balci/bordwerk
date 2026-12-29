/// @file placeholder.hpp
/// @brief A scene that only shows its title: stands in for a built-in scene until it is written.

#ifndef BORD_SRC_APP_SCENES_PLACEHOLDER_HPP
#define BORD_SRC_APP_SCENES_PLACEHOLDER_HPP

#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "bord/app/app.hpp"
#include "bord/app/scene.hpp"
#include "bord/term/event.hpp"
#include "bord/ui/canvas.hpp"

namespace bord::app::detail {

class PlaceholderScene final : public Scene {
public:
    explicit PlaceholderScene(std::string title, const bool is_overlay = false) noexcept
        : title_{std::move(title)}, overlay_{is_overlay} {}
    [[nodiscard]] std::string_view title() const noexcept override { return title_; }
    bool on_event(App& /*app*/, const term::Event& /*event*/) noexcept override { return false; }
    void draw(App& app, ui::Canvas& canvas) noexcept override {
        if (canvas.height() > 0U) {
            canvas.text_aligned(static_cast<std::uint16_t>(canvas.height() / 2U), title_ + " (not built yet)",
                                app.theme().muted, ui::Align::kCenter);
        }
    }
    [[nodiscard]] bool overlay() const noexcept override { return overlay_; }

private:
    std::string title_;
    bool overlay_;
};

}  // namespace bord::app::detail

#endif  // BORD_SRC_APP_SCENES_PLACEHOLDER_HPP
