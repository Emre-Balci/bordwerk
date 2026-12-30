#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "takt/containers/span.hpp"
#include "takt/core/status.hpp"
#include "takt/time/clock.hpp"
#include "bord/app/app.hpp"
#include "bord/app/metrics.hpp"
#include "bord/app/scene.hpp"
#include "bord/app/scenes.hpp"
#include "bord/host/registry.hpp"
#include "bord/term/cell.hpp"
#include "bord/term/event.hpp"
#include "bord/term/utf8.hpp"
#include "bord/ui/canvas.hpp"
#include "bord/ui/chart.hpp"
#include "bord/ui/chrome.hpp"
#include "bord/ui/layout.hpp"
#include "bord/ui/text.hpp"
#include "bord/ui/theme.hpp"

namespace bord::app {

namespace {

constexpr std::uint16_t kTileMinWidth{32U};
constexpr std::uint16_t kTileHeight{6U};
constexpr std::uint16_t kTextTileHeight{4U};
constexpr std::uint16_t kDetailWidth{72U};
constexpr std::uint16_t kDetailHeight{12U};

[[nodiscard]] std::string format_fixed(const double value, const int decimals) noexcept {
    std::array<char, 64> buffer{};
    const int length{std::snprintf(buffer.data(), buffer.size(), "%.*f", decimals, value)};
    return (length > 0) ? std::string{buffer.data()} : std::string{};
}

/// "12.5" plus the unit ("12.5 GiB", "12.5%").
[[nodiscard]] std::string with_unit(std::string text, const std::string& unit) noexcept {
    if (!unit.empty()) {
        if (unit.front() != '%') {
            text.push_back(' ');
        }
        text += unit;
    }
    return text;
}

[[nodiscard]] std::uint16_t tile_height(const host::MetricSpec& spec) noexcept {
    return (spec.kind == host::MetricKind::kText) ? kTextTileHeight : kTileHeight;
}

[[nodiscard]] const term::Style& level_style(const ui::Theme& theme, const Level level) noexcept {
    switch (level) {
        case Level::kWarn:
            return theme.warn;
        case Level::kBad:
            return theme.bad;
        case Level::kUnknown:
            return theme.muted;
        case Level::kNormal:
        default:
            return theme.border;
    }
}

/// The colour of a gauge or sparkline: the level's, the accent when normal.
[[nodiscard]] const term::Style& chart_style(const ui::Theme& theme, const Level level) noexcept {
    return (level == Level::kNormal) ? theme.accent : level_style(theme, level);
}

[[nodiscard]] takt::Span<const float> history_of(const MetricState& state) noexcept {
    return takt::Span<const float>{state.history.data(), state.history.size()};
}

/// The reading as text: the sample's own text when set, else the number (a counter without decimals).
[[nodiscard]] std::string value_text(const host::MetricSpec& spec, const MetricState& state) noexcept {
    if (!state.last.text.empty()) {
        return state.last.text;
    }
    const int decimals{(spec.kind == host::MetricKind::kCounter) ? 0 : 1};
    return with_unit(format_fixed(state.last.value, decimals), spec.unit);
}

/// True when the metric has been sampled and the last sample failed (kNotRunning is such a failure: the service that
/// the metric asks is down).
[[nodiscard]] bool has_error(const MetricState& state) noexcept {
    return state.sampled && (state.status != takt::Status::kOk);
}

void draw_number_tile(const ui::Theme& theme, ui::Canvas& inner, const host::MetricSpec& spec,
                      const MetricState& state) noexcept {
    const std::string text{value_text(spec, state)};
    const term::Style& style{chart_style(theme, state.level)};
    switch (spec.kind) {
        case host::MetricKind::kGauge: {
            inner.text_aligned(0U, text, theme.text, ui::Align::kRight);
            const double range{spec.max - spec.min};
            const float ratio{static_cast<float>((state.last.value - spec.min) / range)};
            ui::draw_gauge(inner, 1U, ratio, {}, style, theme.muted);
            ui::draw_sparkline(inner, 2U, history_of(state), static_cast<float>(spec.min), static_cast<float>(spec.max),
                               style);
            break;
        }
        case host::MetricKind::kCounter: {
            std::string line{text};
            line += "  +";
            line += format_fixed(state.rate, 1);
            line += "/s";
            inner.text(0U, 0U, line, theme.text);
            ui::draw_sparkline(inner, 1U, history_of(state), 0.0F, 0.0F, style);
            break;
        }
        case host::MetricKind::kValue:
        case host::MetricKind::kText:
        default: {
            term::Style big{theme.text};
            big.attrs = static_cast<std::uint8_t>(big.attrs | term::attr::kBold);
            inner.text(0U, 0U, text, big);
            ui::draw_sparkline(inner, 1U, history_of(state), 0.0F, 0.0F, style);
            break;
        }
    }
}

void draw_tile_contents(const ui::Theme& theme, ui::Canvas& inner, const host::MetricSpec& spec,
                        const MetricState& state) noexcept {
    if (has_error(state)) {
        inner.text(0U, 0U, takt::to_string(state.status), theme.bad);
    } else if (!state.sampled) {
        inner.text(0U, 0U, "waiting…", theme.muted);
    } else if (spec.kind == host::MetricKind::kText) {
        // Ignored: what it returns is for scrolling and for the mouse.
        static_cast<void>(ui::draw_paragraph(inner, state.last.text, theme.text));
    } else {
        draw_number_tile(theme, inner, spec, state);
    }
}

/// The tiles that are out of sight on one side.
struct Hidden final {
    std::size_t count{0U};
    std::size_t warn{0U};  ///< of them, at their warn level
    std::size_t bad{0U};   ///< of them, at their bad level or failing: what a tile shows in red

    void add(const MetricState& state) noexcept {
        ++count;
        if ((state.level == Level::kBad) || has_error(state)) {
            ++bad;
        } else if (state.level == Level::kWarn) {
            ++warn;
        } else {
            // Nothing to point out.
        }
    }

    /// "▼ 4 more, 1 bad", in words too as a terminal may have no colours; the arrow alone when @p width is too narrow.
    [[nodiscard]] std::string text(const std::string_view arrow, const std::size_t width) const {
        std::string text{arrow};
        text += ' ';
        text += std::to_string(count);
        text += " more";
        if (bad > 0U) {
            text += ", " + std::to_string(bad) + " bad";
        } else if (warn > 0U) {
            text += ", " + std::to_string(warn) + " warn";
        } else {
            // The count is all there is to say.
        }
        return (term::text_width(text) <= width) ? text : std::string{arrow};
    }

    [[nodiscard]] const term::Style& style(const ui::Theme& theme) const noexcept {
        const term::Style& quiet{(warn > 0U) ? theme.warn : theme.muted};
        return (bad > 0U) ? theme.bad : quiet;
    }
};

/// min, max and the last value of the history.
struct HistoryStats final {
    float low{0.0F};
    float high{0.0F};
    float last{0.0F};
    bool any{false};
};

[[nodiscard]] HistoryStats stats_of(const MetricState& state) noexcept {
    HistoryStats stats{};
    for (const float value : state.history) {
        if (!stats.any) {
            stats.low = value;
            stats.high = value;
            stats.any = true;
        } else {
            stats.low = std::min(stats.low, value);
            stats.high = std::max(stats.high, value);
        }
        stats.last = value;
    }
    return stats;
}

[[nodiscard]] std::string thresholds_text(const host::MetricSpec& spec) noexcept {
    std::string text{};
    const char* const direction{spec.lower_is_worse ? "at or below " : "at or above "};
    if (!std::isnan(spec.warn_at)) {
        text += std::string{"warn "} + direction + with_unit(format_fixed(spec.warn_at, 1), spec.unit);
    }
    if (!std::isnan(spec.bad_at)) {
        text += text.empty() ? "" : ", ";
        text += std::string{"bad "} + direction + with_unit(format_fixed(spec.bad_at, 1), spec.unit);
    }
    return text.empty() ? std::string{"no thresholds"} : text;
}

class DashboardScene final : public Scene {
public:
    DashboardScene() noexcept = default;

    [[nodiscard]] std::string_view title() const noexcept override {
        return "Dashboard";
    }

    bool on_event(App& app, const term::Event& event) noexcept override {
        if (event.type != term::EventType::kKey) {
            return false;
        }
        refresh(app);
        if (detail_) {
            if ((event.key == term::Key::kEscape) || (event.key == term::Key::kEnter)) {
                detail_ = false;
                return true;
            }
            return false;
        }
        if (tiles_.empty()) {
            return handle_reset(app, event);
        }
        if (handle_selection(event)) {
            return true;
        }
        if (event.key == term::Key::kEnter) {
            detail_ = true;
            return true;
        }
        if ((event.key == term::Key::kChar) && ((event.mods & (term::mod::kCtrl | term::mod::kAlt)) == 0U)) {
            return handle_layout_key(app, event.ch);
        }
        return false;
    }

    void update(App& app, takt::Duration /*dt*/) noexcept override {
        app.keep_animating(takt::Duration{std::chrono::seconds{1}});
    }

    void draw(App& app, ui::Canvas& canvas) noexcept override {
        refresh(app);
        const ui::Theme& theme{app.theme()};
        canvas.fill(theme.base);
        if (tiles_.empty()) {
            const bool no_metrics{app.registry().metrics().empty()};
            canvas.text_aligned(static_cast<std::uint16_t>(canvas.height() / 2U),
                                no_metrics ? "This program has no metrics." : "No tiles. Press R to reset the layout.",
                                theme.muted, ui::Align::kCenter);
            return;
        }
        draw_grid(app, canvas);
        if (detail_) {
            draw_detail(app, canvas);
        }
    }

    void key_hints(std::vector<KeyHint>& out) const noexcept override {
        out.push_back({"↑↓←→", "Select"});
        out.push_back({"Enter", "Details"});
        out.push_back({"m/M", "Move later/earlier"});
        out.push_back({"x", "Hide"});
        out.push_back({"R", "Reset layout"});
    }

private:
    /// Rebuilds the tile list (metric indices) from the settings and keeps the selection in range.
    void refresh(App& app) noexcept {
        tiles_.clear();
        const takt::Span<const host::MetricSpec> specs{app.registry().metrics()};
        const std::vector<std::string>& wanted{app.settings().dashboard};
        if (wanted.empty()) {
            for (std::size_t i{0U}; i < specs.size(); ++i) {
                tiles_.push_back(i);
            }
        } else {
            for (const std::string& name : wanted) {
                const host::MetricSpec* const spec{app.registry().find_metric(name)};
                if (spec == nullptr) {
                    continue;
                }
                const std::size_t index{static_cast<std::size_t>(spec - specs.data())};
                if (std::find(tiles_.begin(), tiles_.end(), index) == tiles_.end()) {
                    tiles_.push_back(index);
                }
            }
        }
        selected_ = tiles_.empty() ? 0U : std::min(selected_, tiles_.size() - 1U);
    }

    /// The shown order written into the settings, so a change persists.
    void materialise(App& app) const noexcept {
        const takt::Span<const host::MetricSpec> specs{app.registry().metrics()};
        std::vector<std::string>& order{app.settings().dashboard};
        order.clear();
        for (const std::size_t index : tiles_) {
            order.push_back(specs[index].name);
        }
    }

    static bool handle_reset(App& app, const term::Event& event) noexcept {
        if ((event.key == term::Key::kChar) && (event.ch == U'R')) {
            app.settings().dashboard.clear();
            return true;
        }
        return false;
    }

    bool handle_selection(const term::Event& event) noexcept {
        const std::size_t count{tiles_.size()};
        const std::size_t cols{cols_};
        const char32_t ch{(event.key == term::Key::kChar) ? event.ch : U'\0'};
        if (((event.key == term::Key::kLeft) || (ch == U'h')) && (selected_ > 0U)) {
            --selected_;
        } else if (((event.key == term::Key::kRight) || (ch == U'l')) && ((selected_ + 1U) < count)) {
            ++selected_;
        } else if (((event.key == term::Key::kUp) || (ch == U'k')) && (selected_ >= cols)) {
            selected_ -= cols;
        } else if (((event.key == term::Key::kDown) || (ch == U'j')) && ((selected_ + cols) < count)) {
            selected_ += cols;
        } else if ((event.key != term::Key::kLeft) && (event.key != term::Key::kRight) &&
                   (event.key != term::Key::kUp) && (event.key != term::Key::kDown) && (ch != U'h') && (ch != U'l') &&
                   (ch != U'k') && (ch != U'j')) {
            return false;
        } else {
            // A movement key at the edge of the grid: used, nothing changes.
        }
        return true;
    }

    bool handle_layout_key(App& app, const char32_t ch) noexcept {
        bool used{true};
        if ((ch == U'm') && ((selected_ + 1U) < tiles_.size())) {
            materialise(app);
            std::swap(app.settings().dashboard[selected_], app.settings().dashboard[selected_ + 1U]);
            ++selected_;
        } else if ((ch == U'M') && (selected_ > 0U)) {
            materialise(app);
            std::swap(app.settings().dashboard[selected_], app.settings().dashboard[selected_ - 1U]);
            --selected_;
        } else if ((ch == U'x') && (tiles_.size() > 1U)) {
            materialise(app);
            app.settings().dashboard.erase(app.settings().dashboard.begin() + static_cast<std::ptrdiff_t>(selected_));
        } else if (ch == U'R') {
            app.settings().dashboard.clear();
        } else if ((ch != U'm') && (ch != U'M') && (ch != U'x')) {
            used = false;
        } else {
            // A layout key that has nothing to move or hide: used, nothing changes.
        }
        return used;
    }

    /// The border styles of a tile: its level's colour, the selected one drawn heavy.
    [[nodiscard]] static ui::Theme tile_theme(const ui::Theme& theme, const Level level, const bool selected) noexcept {
        ui::Theme tile{theme};
        if (level != Level::kNormal) {
            tile.border = level_style(theme, level);
            tile.border_focus = tile.border;
            if (selected) {
                tile.box = ui::BoxStyle::kHeavy;
            }
        }
        return tile;
    }

    static void draw_tile(App& app, ui::Canvas& canvas, const ui::Rect& area, const std::size_t metric,
                   const bool selected) noexcept {
        const takt::Span<const host::MetricSpec> specs{app.registry().metrics()};
        const host::MetricSpec& spec{specs[metric]};
        const MetricState& state{app.metrics().states()[metric]};
        const ui::Theme tile{tile_theme(app.theme(), state.level, selected)};
        ui::Canvas inner{ui::draw_panel(canvas, area, spec.title, tile, selected)};
        draw_tile_contents(app.theme(), inner, spec, state);
    }

    void draw_grid(App& app, ui::Canvas& canvas) noexcept {
        const takt::Span<const host::MetricSpec> specs{app.registry().metrics()};
        cols_ = std::max<std::size_t>(1U, canvas.width() / kTileMinWidth);
        const std::size_t count{tiles_.size()};
        const std::size_t rows{(count + cols_ - 1U) / cols_};
        std::vector<std::uint16_t> heights(rows, 0U);
        for (std::size_t i{0U}; i < count; ++i) {
            heights[i / cols_] = std::max(heights[i / cols_], tile_height(specs[tiles_[i]]));
        }
        scroll_to_selection(heights, canvas.height());
        const std::uint16_t tile_width{static_cast<std::uint16_t>(
            (canvas.width() - static_cast<std::uint16_t>(cols_ - 1U)) / static_cast<std::uint16_t>(cols_))};
        std::uint32_t y{0U};
        std::size_t row{first_row_};
        for (; row < rows; ++row) {
            if ((row != first_row_) && ((y + heights[row]) > canvas.height())) {
                break;
            }
            for (std::size_t col{0U}; col < cols_; ++col) {
                const std::size_t slot{(row * cols_) + col};
                if (slot >= count) {
                    break;
                }
                const ui::Rect area{static_cast<std::uint16_t>(col * (static_cast<std::size_t>(tile_width) + 1U)),
                                    static_cast<std::uint16_t>(y), tile_width, tile_height(specs[tiles_[slot]])};
                draw_tile(app, canvas, area, tiles_[slot], slot == selected_);
            }
            y += static_cast<std::uint32_t>(heights[row]) + 1U;
        }
        const auto grid_width{static_cast<std::uint16_t>((cols_ * (static_cast<std::size_t>(tile_width) + 1U)) - 1U)};
        draw_hidden(app, canvas, grid_width, 0U, "▲", 0U, first_row_ * cols_);
        const auto bottom{static_cast<std::uint16_t>((canvas.height() > 0U) ? (canvas.height() - 1U) : 0U)};
        draw_hidden(app, canvas, grid_width, bottom, "▼", row * cols_, count);
    }

    /// Says on row @p y that the tiles [@p begin, @p end) are out of sight, and how many of them are at a bad or a warn
    /// level: at the right end of the grid, where on a tile it covers a piece of the border between its corners.
    void draw_hidden(App& app, ui::Canvas& canvas, const std::uint16_t grid_width, const std::uint16_t y,
                     const std::string_view arrow, const std::size_t begin, const std::size_t end) const noexcept {
        Hidden hidden{};
        for (std::size_t slot{begin}; slot < std::min(end, tiles_.size()); ++slot) {
            hidden.add(app.metrics().states()[tiles_[slot]]);
        }
        constexpr std::uint16_t kFrame{6U};  // of the border: a corner, a dash and a blank on either side
        if ((hidden.count == 0U) || (grid_width <= kFrame)) {
            return;
        }
        const ui::Theme& theme{app.theme()};
        const std::string text{" " + hidden.text(arrow, static_cast<std::size_t>(grid_width) - kFrame) + " "};
        const auto x{static_cast<std::uint16_t>(grid_width - 2U - term::text_width(text))};
        static_cast<void>(canvas.text(x, y, text, hidden.style(theme)));  // what is outside is cut off
    }

    /// Moves first_row_ so that the selected tile's row is wholly in @p height rows (when it can be).
    void scroll_to_selection(const std::vector<std::uint16_t>& heights, const std::uint16_t height) noexcept {
        const std::size_t selected_row{selected_ / cols_};
        first_row_ = std::min(first_row_, selected_row);
        for (std::size_t guard{0U}; guard < heights.size(); ++guard) {
            std::uint32_t used{0U};
            for (std::size_t row{first_row_}; row <= selected_row; ++row) {
                used += static_cast<std::uint32_t>(heights[row]) + ((row > first_row_) ? 1U : 0U);
            }
            if ((used <= height) || (first_row_ >= selected_row)) {
                break;
            }
            ++first_row_;
        }
    }

    void draw_detail(App& app, ui::Canvas& canvas) noexcept {
        const std::size_t metric{tiles_[selected_]};
        const takt::Span<const host::MetricSpec> specs{app.registry().metrics()};
        const host::MetricSpec& spec{specs[metric]};
        const MetricState& state{app.metrics().states()[metric]};
        const ui::Theme& theme{app.theme()};
        const ui::Rect box{ui::centered(canvas.bounds(), kDetailWidth, kDetailHeight)};
        ui::Canvas inner{ui::draw_panel(canvas, box, spec.title, theme, true)};
        if (has_error(state)) {
            inner.text(0U, 0U, takt::to_string(state.status), theme.bad);
        } else if (!state.sampled) {
            inner.text(0U, 0U, "waiting…", theme.muted);
        } else if (spec.kind == host::MetricKind::kText) {
            // Ignored: what it returns is for scrolling and for the mouse.
            static_cast<void>(ui::draw_paragraph(inner, state.last.text, theme.text));
        } else {
            draw_number_detail(theme, inner, spec, state);
        }
        if (inner.height() > 0U) {
            inner.text_aligned(static_cast<std::uint16_t>(inner.height() - 1U), "Enter or Esc closes", theme.muted,
                               ui::Align::kRight);
        }
    }

    static void draw_number_detail(const ui::Theme& theme, ui::Canvas& inner, const host::MetricSpec& spec,
                                   const MetricState& state) noexcept {
        term::Style big{theme.text};
        big.attrs = static_cast<std::uint8_t>(big.attrs | term::attr::kBold);
        inner.text(0U, 0U, value_text(spec, state), big);
        const bool gauge{spec.kind == host::MetricKind::kGauge};
        ui::draw_sparkline(inner, 2U, history_of(state), gauge ? static_cast<float>(spec.min) : 0.0F,
                           gauge ? static_cast<float>(spec.max) : 0.0F, chart_style(theme, state.level));
        const HistoryStats stats{stats_of(state)};
        const std::string numbers{"min " + with_unit(format_fixed(static_cast<double>(stats.low), 1), spec.unit) +
                                  "   max " + with_unit(format_fixed(static_cast<double>(stats.high), 1), spec.unit) +
                                  "   last " + with_unit(format_fixed(static_cast<double>(stats.last), 1), spec.unit)};
        inner.text(0U, 4U, numbers, theme.text);
        inner.text(0U, 5U, thresholds_text(spec), theme.muted);
        if (spec.kind == host::MetricKind::kCounter) {
            inner.text(0U, 6U, "+" + format_fixed(state.rate, 1) + "/s", theme.muted);
        } else if (gauge) {
            inner.text(0U, 6U, "range " + format_fixed(spec.min, 1) + " to " + format_fixed(spec.max, 1), theme.muted);
        } else {
            // A plain value has no range.
        }
    }

    std::vector<std::size_t> tiles_{};  ///< metric indices, in the shown order
    std::size_t selected_{0U};          ///< a position in tiles_
    std::size_t first_row_{0U};
    std::size_t cols_{1U};  ///< columns at the last draw
    bool detail_{false};
};

}  // namespace

std::unique_ptr<Scene> make_dashboard_scene() noexcept {
    return std::make_unique<DashboardScene>();
}

}  // namespace bord::app
