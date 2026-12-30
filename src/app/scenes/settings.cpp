#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bord/app/app.hpp"
#include "bord/app/scene.hpp"
#include "bord/app/scenes.hpp"
#include "bord/app/settings.hpp"
#include "bord/term/event.hpp"
#include "bord/ui/canvas.hpp"
#include "bord/ui/list.hpp"
#include "bord/ui/theme.hpp"
#include "takt/containers/span.hpp"
#include "takt/core/status.hpp"

namespace bord::app {

namespace {

/// The rows, in display order.
enum class Row : std::uint8_t { kTheme, kAnimations, kBadges, kTitle, kHidden, kMouse, kLogPanel };
constexpr std::size_t kRowCount{7U};

/// The row at @p index; an index past the last row means the last row (the switches' default before).
[[nodiscard]] constexpr Row row_at(const std::size_t index) noexcept {
    return (index < kRowCount) ? static_cast<Row>(index) : Row::kMouse;
}

constexpr std::size_t kLabelWidth{16U};

[[nodiscard]] std::string_view animations_name(const Animations value) noexcept {
    switch (value) {
        case Animations::kReduced:
            return "reduced";
        case Animations::kOff:
            return "off";
        case Animations::kFull:
        default:
            return "full";
    }
}

[[nodiscard]] std::string_view on_off(const bool value) noexcept {
    return value ? "on" : "off";
}

[[nodiscard]] std::string_view explanation(const std::size_t row) noexcept {
    switch (row_at(row)) {
        case Row::kTheme:
            return "The colours of every screen; applied at once.";
        case Row::kAnimations:
            return "full: all effects; reduced: shorter ones; off: none (slow links, screen readers).";
        case Row::kBadges:
            return "Show badges in the hub and a toast when one is unlocked.";
        case Row::kTitle:
            return "Start with the title screen.";
        case Row::kHidden:
            return "The file manager lists files whose names start with a dot.";
        case Row::kLogPanel:
            return "The log in the lower half of the screen (Ctrl+T shows or hides it, Ctrl+G focuses it).";
        case Row::kMouse:
        default:
            return "Takes effect next start.";
    }
}

/// The next (@p forward) or previous value of a three-way setting, wrapping.
[[nodiscard]] Animations cycle_animations(const Animations value, const bool forward) noexcept {
    constexpr std::array<Animations, 3U> kOrder{Animations::kFull, Animations::kReduced, Animations::kOff};
    std::size_t index{0U};
    for (std::size_t i{0U}; i < kOrder.size(); ++i) {
        if (kOrder[i] == value) {
            index = i;
        }
    }
    index = forward ? ((index + 1U) % kOrder.size()) : ((index + kOrder.size() - 1U) % kOrder.size());
    return kOrder[index];
}

class SettingsScene final : public Scene {
public:
    SettingsScene() noexcept = default;

    [[nodiscard]] std::string_view title() const noexcept override {
        return "Settings";
    }

    void on_exit(App& app) noexcept override {
        const takt::Status saved{app.save()};
        if (saved == takt::Status::kOk) {
            app.toast("Settings saved", ToastKind::kGood);
        } else {
            app.toast(std::string{"Settings could not be saved: "} + takt::to_string(saved), ToastKind::kBad);
        }
    }

    bool on_event(App& app, const term::Event& event) noexcept override {
        if (event.type != term::EventType::kKey) {
            return false;
        }
        const char32_t ch{(event.key == term::Key::kChar) ? event.ch : U'\0'};
        bool used{true};
        if ((event.key == term::Key::kUp) && (selected_ > 0U)) {
            --selected_;
        } else if ((event.key == term::Key::kDown) && ((selected_ + 1U) < row_count(app))) {
            ++selected_;
        } else if (event.key == term::Key::kLeft) {
            change(app, false);
        } else if ((event.key == term::Key::kRight) || (event.key == term::Key::kEnter) || (ch == U' ')) {
            change(app, true);
        } else if ((event.key != term::Key::kUp) && (event.key != term::Key::kDown)) {
            used = false;
        } else {
            // Up or Down at the end of the list: used, nothing changes.
        }
        return used;
    }

    void draw(App& app, ui::Canvas& canvas) noexcept override {
        const ui::Theme& theme{app.theme()};
        canvas.fill(theme.base);
        std::vector<ui::ListItem> items{};
        for (std::size_t row{0U}; row < row_count(app); ++row) {
            ui::ListItem item{};
            item.text = row_text(app.settings(), row);
            items.push_back(std::move(item));
        }
        const std::uint16_t footer{static_cast<std::uint16_t>(canvas.height() > 2U ? 2U : 0U)};
        ui::Canvas list_area{
            canvas.sub(ui::Rect{0U, 0U, canvas.width(), static_cast<std::uint16_t>(canvas.height() - footer)})};
        ui::ListState list_state{};
        list_state.selected = selected_;
        list_state.clamp(items.size(), list_area.height());
        ui::draw_list(list_area, list_state, takt::Span<const ui::ListItem>{items.data(), items.size()}, theme, true);
        if (footer > 0U) {
            canvas.text_aligned(static_cast<std::uint16_t>(canvas.height() - 1U), explanation(selected_), theme.muted,
                                ui::Align::kLeft);
        }
    }

    void key_hints(std::vector<KeyHint>& out) const noexcept override {
        out.push_back({"↑↓", "Select"});
        out.push_back({"←→", "Change"});
        out.push_back({"Enter", "Change"});
    }

private:
    /// The log panel's row (the last) is left out when the host has no log panel (AppOptions::log_panel).
    [[nodiscard]] static std::size_t row_count(const App& app) noexcept {
        return app.options().log_panel ? kRowCount : (kRowCount - 1U);
    }

    [[nodiscard]] static std::string row_text(const Settings& settings, const std::size_t row) noexcept {
        std::string label{};
        std::string value{};
        switch (row_at(row)) {
            case Row::kTheme:
                label = "Theme";
                value = settings.theme;
                break;
            case Row::kAnimations:
                label = "Animations";
                value = std::string{animations_name(settings.animations)};
                break;
            case Row::kBadges:
                label = "Badges";
                value = std::string{on_off(settings.badges)};
                break;
            case Row::kTitle:
                label = "Title screen";
                value = std::string{on_off(settings.show_title)};
                break;
            case Row::kHidden:
                label = "Hidden files";
                value = std::string{on_off(settings.show_hidden)};
                break;
            case Row::kLogPanel:
                label = "Log panel";
                value = std::string{on_off(settings.log_panel)};
                break;
            case Row::kMouse:
            default:
                label = "Mouse";
                value = std::string{on_off(settings.mouse)};
                break;
        }
        label.resize(kLabelWidth, ' ');
        return " " + label + "‹ " + value + " ›";
    }

    static void change_theme(App& app, const bool forward) noexcept {
        const takt::Span<const ui::Theme> themes{ui::builtin_themes()};
        if (themes.empty()) {
            return;
        }
        std::size_t index{0U};
        for (std::size_t i{0U}; i < themes.size(); ++i) {
            if (themes[i].name == app.settings().theme) {
                index = i;
            }
        }
        index = forward ? ((index + 1U) % themes.size()) : ((index + themes.size() - 1U) % themes.size());
        static_cast<void>(app.set_theme(themes[index].name));  // a name from the list of themes
    }

    void change(App& app, const bool forward) noexcept {
        Settings& settings{app.settings()};
        switch (row_at(selected_)) {
            case Row::kTheme:
                change_theme(app, forward);
                break;
            case Row::kAnimations:
                settings.animations = cycle_animations(settings.animations, forward);
                break;
            case Row::kBadges:
                settings.badges = !settings.badges;
                break;
            case Row::kTitle:
                settings.show_title = !settings.show_title;
                break;
            case Row::kHidden:
                settings.show_hidden = !settings.show_hidden;
                break;
            case Row::kLogPanel:
                app.set_log_panel_visible(!settings.log_panel);
                break;
            case Row::kMouse:
            default:
                settings.mouse = !settings.mouse;
                break;
        }
    }

    std::size_t selected_{0U};
};

}  // namespace

std::unique_ptr<Scene> make_settings_scene() noexcept {
    return std::make_unique<SettingsScene>();
}

}  // namespace bord::app
