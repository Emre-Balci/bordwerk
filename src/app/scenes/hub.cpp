#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "takt/containers/span.hpp"
#include "takt/time/clock.hpp"
#include "bord/app/app.hpp"
#include "bord/app/scene.hpp"
#include "bord/app/scenes.hpp"
#include "bord/host/command.hpp"
#include "bord/term/event.hpp"
#include "bord/ui/animation.hpp"
#include "bord/ui/canvas.hpp"
#include "bord/ui/chrome.hpp"
#include "bord/ui/list.hpp"

namespace bord::app {

namespace {

using namespace std::chrono_literals;

constexpr std::uint16_t kCardWidth{22U};
constexpr std::uint16_t kCardHeight{7U};
constexpr std::uint16_t kMinCardWidth{14U};
constexpr std::uint16_t kMinCardHeight{5U};
constexpr std::uint16_t kHeaderRows{2U};

enum class CardKind : std::uint8_t { kGroup, kCommand, kFiles, kDashboard, kLog, kSettings };

struct Card final {
    CardKind kind{CardKind::kCommand};
    std::string title{};
    std::string subtitle{};
    char32_t icon{U'▶'};
    std::string group{};                          ///< kGroup
    const host::CommandSpec* command{nullptr};    ///< kCommand, and the first command of a group
    std::size_t command_count{0U};
    ui::Tween highlight{0.0F};
};

[[nodiscard]] char32_t command_icon(const host::CommandSpec& command) noexcept {
    return (command.icon != 0U) ? command.icon : U'▶';
}

/// One card per group (at its first command) or ungrouped command, then the built-ins.
void build_cards(const host::Registry& registry, const bool files_read_only, std::vector<Card>& cards) noexcept {
    cards.clear();
    for (const host::CommandSpec& command : registry.commands()) {
        Card* existing{nullptr};
        if (!command.group.empty()) {
            for (Card& card : cards) {
                if ((card.kind == CardKind::kGroup) && (card.group == command.group)) {
                    existing = &card;
                    break;
                }
            }
        }
        if (existing != nullptr) {
            ++existing->command_count;
            continue;
        }
        Card card{};
        card.command = &command;
        card.command_count = 1U;
        card.icon = command_icon(command);
        if (command.group.empty()) {
            card.kind = CardKind::kCommand;
            card.title = command.title;
            card.subtitle = command.summary;
        } else {
            card.kind = CardKind::kGroup;
            card.group = command.group;
            card.title = command.group;
        }
        cards.push_back(std::move(card));
    }
    for (Card& card : cards) {
        if (card.kind != CardKind::kGroup) {
            continue;
        }
        if (card.command_count == 1U) {
            card.subtitle = card.command->summary;
        } else {
            card.subtitle = std::to_string(card.command_count) + " commands";
        }
    }
    const auto builtin = [&cards](const CardKind kind, const char* const title, const char* const subtitle,
                                  const char32_t icon) {
        Card card{};
        card.kind = kind;
        card.title = title;
        card.subtitle = subtitle;
        card.icon = icon;
        cards.push_back(std::move(card));
    };
    builtin(CardKind::kFiles, "Files", files_read_only ? "Browse (read-only)" : "Browse and manage", U'▤');
    builtin(CardKind::kDashboard, "Dashboard", "Live metrics", U'◔');
    builtin(CardKind::kLog, "Log", "What happened", U'≡');
    builtin(CardKind::kSettings, "Settings", "Look and feel", U'⚙');
}

/// Where the grid was drawn last: events (keys that move by rows, mouse) use it.
struct GridGeometry final {
    ui::Rect area{};  ///< the scene's canvas in screen coordinates
    std::uint16_t card_width{kCardWidth};
    std::uint16_t card_height{kCardHeight};
    std::uint16_t columns{1U};
    std::uint16_t left{0U};
    std::uint16_t top{0U};  ///< canvas row of the grid's first visible row
    std::uint16_t visible_rows{1U};
};

class HubScene final : public Scene {
public:
    HubScene() noexcept = default;

    [[nodiscard]] std::string_view title() const noexcept override { return "Hub"; }

    void on_enter(App& app) noexcept override { ensure_cards(app); }

    bool on_event(App& app, const term::Event& event) noexcept override {
        ensure_cards(app);
        if (cards_.empty()) {
            return false;
        }
        if (event.type == term::EventType::kMouse) {
            return on_mouse(app, event);
        }
        if (event.type != term::EventType::kKey) {
            return false;
        }
        return on_key(app, event);
    }

    void update(App& app, const takt::Duration dt) noexcept override {
        ensure_cards(app);
        const takt::Duration span{(app.settings().animations == Animations::kReduced) ? 300ms : 150ms};
        for (std::size_t i{0U}; i < cards_.size(); ++i) {
            Card& card{cards_[i]};
            const float want{(i == selected_) ? 1.0F : 0.0F};
            if (!app.animate()) {
                card.highlight = ui::Tween{want};
                continue;
            }
            if (!(card.highlight.target() > (want - 0.5F)) || !(card.highlight.target() < (want + 0.5F))) {
                card.highlight.start(want, span, ui::Ease::kOutCubic);
            }
            card.highlight.update(dt);
            if (!card.highlight.done()) {
                app.keep_animating(100ms);
            }
        }
    }

    void draw(App& app, ui::Canvas& canvas) noexcept override {
        ensure_cards(app);
        const ui::Theme& theme{app.theme()};
        const std::uint16_t width{canvas.width()};
        const std::uint16_t height{canvas.height()};
        geometry_.area = canvas.area();
        draw_header(app, canvas);
        const bool badge_row{badges_visible(app)};
        const std::uint16_t reserved{static_cast<std::uint16_t>(kHeaderRows + (badge_row ? 2U : 0U))};
        const std::uint16_t grid_height{static_cast<std::uint16_t>((height > reserved) ? (height - reserved) : 0U)};
        layout(width, grid_height);
        keep_selection_visible();
        draw_cards(canvas, theme);
        if (badge_row && (height > 0U)) {
            draw_badges(app, canvas, static_cast<std::uint16_t>(height - 1U));
        }
    }

    void key_hints(std::vector<KeyHint>& out) const noexcept override {
        out.push_back({"Arrows", "Move"});
        out.push_back({"Enter", "Open"});
        out.push_back({"1-9", "Jump"});
    }

private:
    void ensure_cards(App& app) noexcept {
        if (!built_) {
            build_cards(app.registry(), app.options().files_read_only, cards_);
            for (std::size_t i{0U}; i < cards_.size(); ++i) {
                cards_[i].highlight = ui::Tween{(i == selected_) ? 1.0F : 0.0F};
            }
            built_ = true;
        }
    }

    [[nodiscard]] static bool badges_visible(App& app) noexcept {
        return app.settings().badges && !app.registry().milestones().empty();
    }

    static void draw_header(App& app, ui::Canvas& canvas) noexcept {
        const ui::Theme& theme{app.theme()};
        const std::string& name{app.registry().app_name()};
        const std::uint16_t used{canvas.text(1U, 0U, name, theme.title)};
        if (!app.registry().tagline().empty() && (used > 0U)) {
            // Ignored: what is outside is cut off.
            static_cast<void>(canvas.text(static_cast<std::uint16_t>(1U + used + 2U), 0U, app.registry().tagline(),
                                          theme.muted));
        }
    }

    void layout(const std::uint16_t width, const std::uint16_t grid_height) noexcept {
        GridGeometry& g{geometry_};
        g.card_width = std::clamp(width, kMinCardWidth, kCardWidth);
        g.card_height = std::clamp(grid_height, kMinCardHeight, kCardHeight);
        g.columns = static_cast<std::uint16_t>(std::max<std::uint32_t>(1U, (width + 1U) / (g.card_width + 1U)));
        const std::uint16_t used{static_cast<std::uint16_t>((g.columns * g.card_width) + (g.columns - 1U))};
        g.left = static_cast<std::uint16_t>((width > used) ? ((width - used) / 2U) : 0U);
        g.top = kHeaderRows;
        g.visible_rows = static_cast<std::uint16_t>(
            std::max<std::uint32_t>(1U, (grid_height + 1U) / (g.card_height + 1U)));
    }

    void keep_selection_visible() noexcept {
        const std::size_t row{selected_ / geometry_.columns};
        if (row < first_row_) {
            first_row_ = row;
        } else if (row >= (first_row_ + geometry_.visible_rows)) {
            first_row_ = row - geometry_.visible_rows + 1U;
        } else {
            // Already visible.
        }
    }

    [[nodiscard]] ui::Rect card_rect(const std::size_t index) const noexcept {
        const GridGeometry& g{geometry_};
        const std::size_t row{(index / g.columns) - first_row_};
        const std::size_t column{index % g.columns};
        const auto x{static_cast<std::uint16_t>(g.left + (column * (g.card_width + 1U)))};
        const auto y{static_cast<std::uint16_t>(g.top + (row * (g.card_height + 1U)))};
        return ui::Rect{x, y, g.card_width, g.card_height};
    }

    void draw_cards(ui::Canvas& canvas, const ui::Theme& theme) const noexcept {
        const GridGeometry& g{geometry_};
        const std::size_t first{first_row_ * g.columns};
        const std::size_t last{std::min(cards_.size(), first + (static_cast<std::size_t>(g.visible_rows) * g.columns))};
        for (std::size_t i{first}; i < last; ++i) {
            const Card& card{cards_[i]};
            ui::CardInfo info{};
            info.title = card.title;
            info.subtitle = card.subtitle;
            info.icon = card.icon;
            draw_card_at(canvas, card_rect(i), info, card.highlight.value(), theme);
        }
        const std::uint16_t x{static_cast<std::uint16_t>((canvas.width() > 0U) ? (canvas.width() - 1U) : 0U)};
        if (first_row_ > 0U) {
            static_cast<void>(canvas.text(x, g.top, "▲", theme.muted));  // what is outside is cut off
        }
        if (last < cards_.size()) {
            // Ignored: what is outside is cut off.
            static_cast<void>(canvas.text(x, static_cast<std::uint16_t>(canvas.height() - 1U), "▼", theme.muted));
        }
    }

    static void draw_card_at(ui::Canvas& canvas, const ui::Rect& rect, const ui::CardInfo& info, const float highlight,
                             const ui::Theme& theme) noexcept {
        ui::draw_card(canvas, rect, info, highlight, theme);
    }

    static void draw_badges(App& app, ui::Canvas& canvas, const std::uint16_t y) noexcept {
        const ui::Theme& theme{app.theme()};
        std::uint16_t x{1U};
        std::size_t unlocked{0U};
        const auto& names{app.state().unlocked};
        for (const host::MilestoneSpec& milestone : app.registry().milestones()) {
            const bool has{std::find(names.begin(), names.end(), milestone.name) != names.end()};
            if (has) {
                ++unlocked;
            }
            x = static_cast<std::uint16_t>(
                x + canvas.put(x, y, has ? milestone.badge : U'·', has ? theme.accent : theme.muted));
            ++x;
        }
        const std::string summary{" " + std::to_string(unlocked) + "/" +
                                  std::to_string(app.registry().milestones().size()) + " badges"};
        static_cast<void>(canvas.text(x, y, summary, theme.muted));  // what is outside is cut off
    }

    void select(const std::size_t index) noexcept { selected_ = std::min(index, cards_.size() - 1U); }

    bool on_key(App& app, const term::Event& event) noexcept {
        const std::size_t columns{geometry_.columns};
        const std::size_t count{cards_.size()};
        bool used{true};
        if (event.key == term::Key::kLeft) {
            select(selected_ - ((selected_ > 0U) ? 1U : 0U));
        } else if (event.key == term::Key::kRight) {
            select(selected_ + 1U);
        } else if (event.key == term::Key::kUp) {
            select(selected_ - ((selected_ >= columns) ? columns : 0U));
        } else if (event.key == term::Key::kDown) {
            move_down(columns, count);
        } else if (event.key == term::Key::kHome) {
            select(0U);
        } else if (event.key == term::Key::kEnd) {
            select(count - 1U);
        } else if (event.key == term::Key::kEnter) {
            open(app, selected_);
        } else if (event.key == term::Key::kChar) {
            used = on_char(app, event);
        } else {
            used = false;
        }
        return used;
    }

    void move_down(const std::size_t columns, const std::size_t count) noexcept {
        if ((selected_ + columns) < count) {
            selected_ += columns;
        } else if ((selected_ / columns) < ((count - 1U) / columns)) {
            selected_ = count - 1U;
        } else {
            // Last row: stay.
        }
    }

    bool on_char(App& app, const term::Event& event) noexcept {
        if (event.mods != term::mod::kNone) {
            return false;
        }
        bool used{true};
        const std::size_t columns{geometry_.columns};
        if ((event.ch >= U'1') && (event.ch <= U'9')) {
            const std::size_t index{event.ch - U'1'};
            if (index < cards_.size()) {
                selected_ = index;
            }
        } else if (event.ch == U'h') {
            select(selected_ - ((selected_ > 0U) ? 1U : 0U));
        } else if (event.ch == U'l') {
            select(selected_ + 1U);
        } else if (event.ch == U'k') {
            select(selected_ - ((selected_ >= columns) ? columns : 0U));
        } else if (event.ch == U'j') {
            move_down(columns, cards_.size());
        } else if (event.ch == U' ') {
            open(app, selected_);
        } else {
            used = false;
        }
        return used;
    }

    bool on_mouse(App& app, const term::Event& event) noexcept {
        if ((event.mouse_action != term::MouseAction::kPress) || (event.mouse_button != term::MouseButton::kLeft)) {
            return false;
        }
        const GridGeometry& g{geometry_};
        if ((event.x < g.area.x) || (event.y < g.area.y)) {
            return false;
        }
        const auto px{static_cast<std::uint16_t>(event.x - g.area.x)};
        const auto py{static_cast<std::uint16_t>(event.y - g.area.y)};
        const std::size_t first{first_row_ * g.columns};
        const std::size_t last{std::min(cards_.size(), first + (static_cast<std::size_t>(g.visible_rows) * g.columns))};
        for (std::size_t i{first}; i < last; ++i) {
            if (card_rect(i).contains(px, py)) {
                if (i == selected_) {
                    open(app, i);
                } else {
                    selected_ = i;
                }
                return true;
            }
        }
        return false;
    }

    void open(App& app, const std::size_t index) noexcept {
        const Card& card{cards_[index]};
        switch (card.kind) {
        case CardKind::kGroup:
            if (card.command_count > 1U) {
                app.push(make_group_scene(card.group), Transition::kSlideLeft);
            } else {
                app.push(make_runner_scene(*card.command), Transition::kSlideLeft);
            }
            break;
        case CardKind::kCommand:
            app.push(make_runner_scene(*card.command), Transition::kSlideLeft);
            break;
        case CardKind::kFiles:
            app.push(make_files_scene(), Transition::kSlideLeft);
            break;
        case CardKind::kDashboard:
            app.push(make_dashboard_scene(), Transition::kSlideLeft);
            break;
        case CardKind::kLog:
            app.push(make_log_scene(), Transition::kSlideLeft);
            break;
        case CardKind::kSettings:
            app.push(make_settings_scene(), Transition::kSlideLeft);
            break;
        }
    }

    std::vector<Card> cards_{};
    bool built_{false};
    std::size_t selected_{0U};
    std::size_t first_row_{0U};
    GridGeometry geometry_{};
};

/// The commands of one group as a list.
class GroupScene final : public Scene {
public:
    explicit GroupScene(std::string group) noexcept : group_{std::move(group)} {}

    [[nodiscard]] std::string_view title() const noexcept override { return group_; }

    void on_enter(App& app) noexcept override { ensure_items(app); }

    bool on_event(App& app, const term::Event& event) noexcept override {
        ensure_items(app);
        if ((event.type == term::EventType::kKey) && (event.key == term::Key::kEnter) && !commands_.empty()) {
            state_.clamp(commands_.size(), 1U);
            app.push(make_runner_scene(*commands_[state_.selected]), Transition::kSlideLeft);
            return true;
        }
        return ui::list_navigate(state_, event, items_.size(), view_);
    }

    void draw(App& app, ui::Canvas& canvas) noexcept override {
        ensure_items(app);
        const ui::Rect inner{canvas.bounds().inset(1U)};
        ui::Canvas list{canvas.sub(inner)};
        view_ = list.area();
        state_.clamp(items_.size(), list.height());
        ui::draw_list(list, state_, takt::Span<const ui::ListItem>{items_.data(), items_.size()}, app.theme(), true);
    }

    void key_hints(std::vector<KeyHint>& out) const noexcept override {
        out.push_back({"Up/Down", "Move"});
        out.push_back({"Enter", "Open"});
        out.push_back({"Esc", "Back"});
    }

private:
    void ensure_items(App& app) noexcept {
        if (built_) {
            return;
        }
        built_ = true;
        for (const host::CommandSpec& command : app.registry().commands()) {
            if (command.group == group_) {
                commands_.push_back(&command);
                ui::ListItem item{};
                item.icon = command_icon(command);
                item.text = command.title;
                if (!command.summary.empty()) {
                    item.text += " — " + command.summary;
                }
                items_.push_back(std::move(item));
            }
        }
    }

    std::string group_;
    std::vector<const host::CommandSpec*> commands_{};
    std::vector<ui::ListItem> items_{};
    ui::ListState state_{};
    ui::Rect view_{};
    bool built_{false};
};

}  // namespace

std::unique_ptr<Scene> make_hub_scene() noexcept { return std::make_unique<HubScene>(); }

std::unique_ptr<Scene> make_group_scene(std::string group) noexcept {
    return std::make_unique<GroupScene>(std::move(group));
}

}  // namespace bord::app
