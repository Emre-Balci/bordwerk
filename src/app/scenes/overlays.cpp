#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bord/app/app.hpp"
#include "bord/app/scenes.hpp"
#include "bord/host/command.hpp"
#include "bord/term/event.hpp"
#include "bord/term/utf8.hpp"
#include "bord/ui/canvas.hpp"
#include "bord/ui/chrome.hpp"
#include "bord/ui/layout.hpp"
#include "bord/ui/list.hpp"
#include "bord/ui/text.hpp"
#include "bord/ui/text_input.hpp"
#include "bord/ui/theme.hpp"
#include "takt/containers/span.hpp"

namespace bord::app {

namespace {

// --- Help ---------------------------------------------------------------------------------------------------------

class HelpScene final : public Scene {
public:
    HelpScene() noexcept = default;
    [[nodiscard]] std::string_view title() const noexcept override {
        return "Help";
    }
    [[nodiscard]] bool overlay() const noexcept override {
        return true;
    }

    void on_enter(App& app) noexcept override {
        hints_.clear();
        app.current_key_hints(app.below_top(), hints_, true);
        if (!hints_.empty()) {
            hints_.push_back({});  // an empty row before the keys that work everywhere
        }
        hints_.push_back({"Esc/q", "Back"});
        hints_.push_back({"?", "Help"});
        hints_.push_back({":", "Palette"});
        if (app.options().log_panel) {
            hints_.push_back({"Ctrl+G/F9", "Log panel: focus"});
            hints_.push_back({"Ctrl+T/F12", "Log panel: show/hide"});
        }
        hints_.push_back({"Ctrl+L", "Redraw"});
        hints_.push_back({"Ctrl+C", "Quit"});
    }

    bool on_event(App& app, const term::Event& event) noexcept override {
        if (ui::scroll_navigate(scroll_, event)) {
            return true;
        }
        const bool press{(event.type == term::EventType::kMouse) && (event.mouse_action == term::MouseAction::kPress)};
        const bool used{(event.type == term::EventType::kKey) || press};
        if (used) {
            app.pop();
        }
        return used;
    }

    void draw(App& app, ui::Canvas& canvas) noexcept override {
        const ui::Theme& theme{app.theme()};
        std::size_t key_width{0U};
        std::size_t text_width{0U};
        for (const KeyHint& hint : hints_) {
            key_width = std::max(key_width, term::text_width(hint.keys));
            text_width = std::max(text_width, term::text_width(hint.action));
        }
        const auto width{static_cast<std::uint16_t>(
            std::min<std::size_t>(canvas.width(), std::max<std::size_t>(30U, key_width + text_width + 8U)))};
        const auto height{static_cast<std::uint16_t>(std::min<std::size_t>(canvas.height(), hints_.size() + 2U))};
        const ui::Rect box{ui::centered(canvas.bounds(), width, height)};
        ui::Canvas inner{ui::draw_panel(canvas, box, "Help", theme, true)};
        scroll_.fit(hints_.size(), inner.height());
        for (std::uint16_t y{0U}; (y < inner.height()) && ((scroll_.first + y) < hints_.size()); ++y) {
            draw_hint(inner, y, hints_[scroll_.first + y], key_width, theme);
        }
        ui::draw_scroll_marks(inner, 0U, scroll_, theme);
    }

    void key_hints(std::vector<KeyHint>& out) const noexcept override {
        if (scroll_.end > 0U) {
            out.push_back({"Up/Down", "More"});
        }
        out.push_back({"Any key", "Close"});
    }

private:
    static void draw_hint(ui::Canvas& canvas, const std::uint16_t y, const KeyHint& hint, const std::size_t key_width,
                          const ui::Theme& theme) noexcept {
        canvas.text(1U, y, hint.keys, theme.accent);
        canvas.text(static_cast<std::uint16_t>(3U + key_width), y, hint.action, theme.text);
    }

    std::vector<KeyHint> hints_{};
    ui::ScrollState scroll_{};
};

// --- Palette ------------------------------------------------------------------------------------------------------

constexpr std::size_t kMaxShown{12U};
constexpr std::uint16_t kMaxWidth{70U};

enum class Action : std::uint8_t { kRun, kHub, kFiles, kDashboard, kLog, kSettings, kTheme };

struct Entry final {
    std::string text{};
    Action action{Action::kHub};
    const host::CommandSpec* command{nullptr};
    std::string theme{};
};

struct Match final {
    std::size_t index{0U};
    bool word_start{false};
    std::size_t first{0U};
    std::size_t length{0U};
};

[[nodiscard]] char lower(const char c) noexcept {
    return ((c >= 'A') && (c <= 'Z')) ? static_cast<char>(c - 'A' + 'a') : c;
}

[[nodiscard]] bool is_word_char(const char c) noexcept {
    return ((c >= '0') && (c <= '9')) || ((c >= 'a') && (c <= 'z')) || ((c >= 'A') && (c <= 'Z'));
}

/// Case-insensitive subsequence of @p query in @p text; @p first receives where the first character matched.
[[nodiscard]] bool subsequence(const std::string& query, const std::string& text, std::size_t& first) noexcept {
    std::size_t at{0U};
    bool found_first{false};
    for (const char wanted : query) {
        while ((at < text.size()) && (lower(text[at]) != lower(wanted))) {
            ++at;
        }
        if (at >= text.size()) {
            return false;
        }
        if (!found_first) {
            first = at;
            found_first = true;
        }
        ++at;
    }
    return true;
}

[[nodiscard]] bool better(const Match& a, const Match& b) noexcept {
    if (a.word_start != b.word_start) {
        return a.word_start;
    }
    if (a.first != b.first) {
        return a.first < b.first;
    }
    if (a.length != b.length) {
        return a.length < b.length;
    }
    return a.index < b.index;
}

class PaletteScene final : public Scene {
public:
    PaletteScene() noexcept = default;
    [[nodiscard]] std::string_view title() const noexcept override {
        return "Palette";
    }
    [[nodiscard]] bool overlay() const noexcept override {
        return true;
    }

    void on_enter(App& app) noexcept override {
        build_entries(app);
        refilter();
    }

    bool on_event(App& app, const term::Event& event) noexcept override {
        if (event.type == term::EventType::kMouse) {
            return true;
        }
        if (event.type != term::EventType::kKey) {
            return event.type == term::EventType::kPaste ? handle_input(event) : false;
        }
        const bool ctrl{(event.mods & term::mod::kCtrl) != 0U};
        const bool global{ctrl && (event.key == term::Key::kChar) && ((event.ch == U'c') || (event.ch == U'l'))};
        if (global) {
            return false;
        }
        if (event.key == term::Key::kUp) {
            move(-1);
        } else if (event.key == term::Key::kDown) {
            move(1);
        } else if (event.key == term::Key::kEscape) {
            app.pop();
        } else if (event.key == term::Key::kEnter) {
            choose(app);
        } else {
            static_cast<void>(handle_input(event));  // the last one asked
        }
        return true;
    }

    void draw(App& app, ui::Canvas& canvas) noexcept override {
        const ui::Theme& theme{app.theme()};
        const std::size_t canvas_width{canvas.width()};
        const auto width{static_cast<std::uint16_t>(
            std::min<std::size_t>(kMaxWidth, canvas_width > 4U ? canvas_width - 4U : canvas_width))};
        const std::size_t shown{std::min(matches_.size(), kMaxShown)};
        const std::size_t list_rows{std::max<std::size_t>(shown, 1U)};
        const auto height{static_cast<std::uint16_t>(std::min<std::size_t>(canvas.height(), list_rows + 4U))};
        const auto x{static_cast<std::uint16_t>((canvas.width() - width) / 2U)};
        const ui::Rect box{x, canvas.height() > 6U ? std::uint16_t{1U} : std::uint16_t{0U}, width, height};
        ui::Canvas inner{ui::draw_panel(canvas, box, "Palette", theme, true)};
        if (inner.width() < 3U) {
            return;
        }
        inner.text(0U, 0U, "›", theme.accent);
        ui::Canvas field{inner.sub(ui::Rect{2U, 0U, static_cast<std::uint16_t>(inner.width() - 2U), 1U})};
        const std::uint16_t cursor_x{input_.draw(field, theme, "Type to search…")};
        app.show_cursor(static_cast<std::uint16_t>(field.area().x + cursor_x), field.area().y);
        inner.hline(0U, 1U, inner.width(), U'─', theme.border);
        if (matches_.empty()) {
            inner.text(1U, 2U, "No matches", theme.muted);
            return;
        }
        std::vector<ui::ListItem> items{};
        items.reserve(shown);
        for (std::size_t i{0U}; i < shown; ++i) {
            ui::ListItem item{};
            item.text = entries_[matches_[i]].text;
            items.push_back(std::move(item));
        }
        state_.clamp(shown, static_cast<std::uint16_t>(shown));
        ui::Canvas list_canvas{inner.sub(ui::Rect{0U, 2U, inner.width(), static_cast<std::uint16_t>(shown)})};
        ui::draw_list(list_canvas, state_, takt::Span<const ui::ListItem>{items}, theme, true);
    }

    void key_hints(std::vector<KeyHint>& out) const noexcept override {
        out.push_back({"↑/↓", "Choose"});
        out.push_back({"Enter", "Go"});
        out.push_back({"Esc", "Close"});
    }

private:
    void build_entries(App& app) noexcept {
        entries_.clear();
        for (const host::CommandSpec& command : app.registry().commands()) {
            entries_.push_back(Entry{"Run: " + command.title, Action::kRun, &command, {}});
        }
        entries_.push_back(Entry{"Go: Hub", Action::kHub, nullptr, {}});
        entries_.push_back(Entry{"Go: Files", Action::kFiles, nullptr, {}});
        entries_.push_back(Entry{"Go: Dashboard", Action::kDashboard, nullptr, {}});
        entries_.push_back(Entry{"Go: Log", Action::kLog, nullptr, {}});
        entries_.push_back(Entry{"Go: Settings", Action::kSettings, nullptr, {}});
        for (const ui::Theme& theme : ui::builtin_themes()) {
            const std::string name{theme.name};
            entries_.push_back(Entry{"Theme: " + name, Action::kTheme, nullptr, name});
        }
    }

    void refilter() noexcept {
        std::vector<Match> found{};
        const std::string& query{input_.text()};
        for (std::size_t i{0U}; i < entries_.size(); ++i) {
            const std::string& text{entries_[i].text};
            std::size_t first{0U};
            if (subsequence(query, text, first)) {
                const bool word_start{(first == 0U) || !is_word_char(text[first - 1U])};
                found.push_back(Match{i, word_start, first, text.size()});
            }
        }
        if (!query.empty()) {
            std::sort(found.begin(), found.end(), better);
        }
        if (found.size() > kMaxShown) {
            found.resize(kMaxShown);
        }
        matches_.clear();
        for (const Match& match : found) {
            matches_.push_back(match.index);
        }
        state_ = ui::ListState{};
    }

    bool handle_input(const term::Event& event) noexcept {
        const ui::InputResult result{input_.handle(event)};
        if (result == ui::InputResult::kChanged) {
            refilter();
        }
        return true;
    }

    void move(const int delta) noexcept {
        if (matches_.empty()) {
            return;
        }
        const std::size_t count{matches_.size()};
        state_.selected = (delta < 0) ? ((state_.selected + count - 1U) % count) : ((state_.selected + 1U) % count);
        state_.clamp(count, static_cast<std::uint16_t>(count));
    }

    void choose(App& app) noexcept {
        if (state_.selected >= matches_.size()) {
            return;
        }
        // Copy what is needed: the palette is retired by the pop.
        const Entry entry{entries_[matches_[state_.selected]]};
        app.pop();
        switch (entry.action) {
            case Action::kRun:
                app.push(make_runner_scene(*entry.command), Transition::kSlideLeft);
                break;
            case Action::kHub:
                app.push(make_hub_scene(), Transition::kSlideLeft);
                break;
            case Action::kFiles:
                app.push(make_files_scene(), Transition::kSlideLeft);
                break;
            case Action::kDashboard:
                app.push(make_dashboard_scene(), Transition::kSlideLeft);
                break;
            case Action::kLog:
                app.push(make_log_scene(), Transition::kSlideLeft);
                break;
            case Action::kSettings:
                app.push(make_settings_scene(), Transition::kSlideLeft);
                break;
            case Action::kTheme:
                if (app.set_theme(entry.theme) == takt::Status::kOk) {
                    app.toast("Theme: " + entry.theme);
                }
                break;
        }
    }

    ui::TextInput input_{};
    ui::ListState state_{};
    std::vector<Entry> entries_{};
    std::vector<std::size_t> matches_{};
};

}  // namespace

std::unique_ptr<Scene> make_help_scene() noexcept {
    return std::make_unique<HelpScene>();
}

std::unique_ptr<Scene> make_palette_scene() noexcept {
    return std::make_unique<PaletteScene>();
}

}  // namespace bord::app
