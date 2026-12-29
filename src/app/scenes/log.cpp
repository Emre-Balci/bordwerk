#include <memory>
#include <string_view>
#include <vector>

#include "../log_panel.hpp"
#include "bord/app/app.hpp"
#include "bord/app/scene.hpp"
#include "bord/app/scenes.hpp"
#include "bord/term/event.hpp"
#include "bord/ui/canvas.hpp"

namespace bord::app {

namespace {

/// The log full size: the App's log panel (the same filters, search and view as the lower-half panel), which is
/// hidden while this scene is shown.
class LogScene final : public Scene {
public:
    LogScene() noexcept = default;

    [[nodiscard]] std::string_view title() const noexcept override {
        return "Log";
    }

    [[nodiscard]] bool hides_log_panel() const noexcept override {
        return true;
    }

    bool on_event(App& app, const term::Event& event) noexcept override {
        return app.log_panel().handle_event(app, event);
    }

    void draw(App& app, ui::Canvas& canvas) noexcept override {
        app.log_panel().draw(app, canvas, true);
    }

    void key_hints(std::vector<KeyHint>& out) const noexcept override {
        if (panel_ != nullptr) {
            panel_->key_hints(out);
        }
    }

    void help_keys(std::vector<KeyHint>& out) const noexcept override {
        if (panel_ != nullptr) {
            panel_->key_hints(out, true);
        }
    }

    void on_enter(App& app) noexcept override {
        panel_ = &app.log_panel();
    }

private:
    LogPanel* panel_{nullptr};
};

}  // namespace

std::unique_ptr<Scene> make_log_scene() noexcept {
    return std::make_unique<LogScene>();
}

}  // namespace bord::app
